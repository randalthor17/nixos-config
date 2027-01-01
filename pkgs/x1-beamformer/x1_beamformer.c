/*
 * x1_beamformer: adaptive MVDR beamformer for the ThinkPad X1 Carbon 7th's 4-mic array, as a LADSPA plugin.
 *
 * Geometry from Lenovo/Fortemedia's RTMICAR_17AA2293.dat: a linear array along the top of the lid, mics at
 * x = -91, -55, +55, +91 mm. Checked against recordings: channel 0..3 of the SOF "Mic1" source are those
 * positions, left to right as seen by the user. That file's band is 100..7500 Hz; this uses 100..2000 (below).
 *
 * Processing: 512-point STFT, hop 256, sqrt-Hann analysis and synthesis (latency 512 samples). Per bin, the
 * noise covariance R is learnt from frames that are quiet or dominated by off-axis sound, and the output is
 *   w = (R + dI)^-1 a / (a^H (R + dI)^-1 a),  y = w^H x
 * with a the steering vector toward the tracked talker (or a fixed Angle). Diagonal loading d plus a
 * white-noise-gain limit keep it from amplifying sensor noise at low frequencies, where the array is
 * small compared to the wavelength; if the limit can't be met the bin falls back to delay-and-sum.
 * Outside the band, and until enough noise has been seen, every bin is delay-and-sum.
 *
 * Measured offline on this laptop (speech from the front plus a second talker at +-56 deg, 0 dB SIR, room
 * recordings): +3.6 / +4.2 dB SIR over delay-and-sum, target level within 0.8 dB, with loading 0.003
 * and a white-noise-gain limit of 10x delay-and-sum's. Gains flatten there: reverberation, not the
 * constraints, limits a 4-mic, 18 cm array.
 *
 * Built with -DX1BF_CLI it is also a command-line filter: interleaved 4-channel float32 on stdin,
 * mono float32 on stdout (argv: sample rate, angle, adaptive).
 */
#include <complex.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NMIC 4
#define N 512
#define HOP (N / 2)
#define NBIN (N / 2 + 1)

static const double mic_x[NMIC] = { -0.091, -0.055, 0.055, 0.091 };
static const double speed_of_sound = 343.0;
/* MVDR only up to 2 kHz. Above that the 182 mm outer pair aliases spatially, the noise estimate can't tell the
 * talker from interference, and adapting only dulled front speech (1.2..6 kHz -2.6 dB at 7500 Hz vs -1.5 dB at
 * 2000 Hz) while rejection of a second talker stayed the same (+3.6/+4.2 dB). Fortemedia's file says 7500. */
static const double band_lo = 100.0, band_hi = 2000.0;
static double wng_factor = 10.0; /* |w|^2 may be at most this times delay-and-sum's 1/NMIC */

typedef double complex cplx;

typedef struct {
    double fs;
    double win[N];
    float in[NMIC][N];       /* last N input samples per mic */
    double acc[N];           /* overlap-add accumulator */
    float out_ready[HOP];    /* output of the last frame, played during the next hop */
    int count;               /* samples since the last frame */
    cplx R[NBIN][NMIC][NMIC];
    cplx w[NBIN][NMIC];
    double noise_floor;
    long noise_frames;
    double angle_deg;        /* steering angle the current weights were built for */
    int adaptive_was;
    int frozen;              /* CLI test only: use w as given, no adaptation */
    double track_deg;        /* tracked talker direction */
    double steer_built;      /* direction the delay-and-sum weights were last built for */
    cplx X[NMIC][N], Y[N];   /* FFT scratch */
    /* LADSPA ports */
    const float *port_in[NMIC];
    float *port_out;
    const float *port_angle, *port_adaptive, *port_loading, *port_dirthr, *port_track;
} X1BF;

static void fft(cplx *x, int inverse) {
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { cplx t = x[i]; x[i] = x[j]; x[j] = t; }
    }
    for (int len = 2; len <= N; len <<= 1) {
        double ang = 2 * M_PI / len * (inverse ? 1 : -1);
        cplx wl = cos(ang) + I * sin(ang);
        for (int i = 0; i < N; i += len) {
            cplx w = 1;
            for (int k = 0; k < len / 2; k++) {
                cplx u = x[i + k], v = x[i + k + len / 2] * w;
                x[i + k] = u + v;
                x[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse)
        for (int i = 0; i < N; i++) x[i] /= N;
}

static void steering(const X1BF *s, int k, double angle_deg, cplx a[NMIC]) {
    double f = k * s->fs / N, th = angle_deg * M_PI / 180.0;
    for (int m = 0; m < NMIC; m++) {
        double tau = mic_x[m] * sin(th) / speed_of_sound; /* arrival delay at mic m vs array centre */
        a[m] = cexp(-I * 2 * M_PI * f * tau);
    }
}

/* Solve (A) z = b for a 4x4 complex system, Gaussian elimination with partial pivoting. */
static int solve4(cplx A[NMIC][NMIC], cplx b[NMIC], cplx z[NMIC]) {
    cplx M[NMIC][NMIC + 1];
    for (int i = 0; i < NMIC; i++) {
        for (int j = 0; j < NMIC; j++) M[i][j] = A[i][j];
        M[i][NMIC] = b[i];
    }
    for (int c = 0; c < NMIC; c++) {
        int p = c;
        for (int r = c + 1; r < NMIC; r++)
            if (cabs(M[r][c]) > cabs(M[p][c])) p = r;
        if (cabs(M[p][c]) < 1e-300) return 0;
        if (p != c)
            for (int j = 0; j <= NMIC; j++) { cplx t = M[c][j]; M[c][j] = M[p][j]; M[p][j] = t; }
        for (int r = c + 1; r < NMIC; r++) {
            cplx f = M[r][c] / M[c][c];
            for (int j = c; j <= NMIC; j++) M[r][j] -= f * M[c][j];
        }
    }
    for (int i = NMIC - 1; i >= 0; i--) {
        cplx t = M[i][NMIC];
        for (int j = i + 1; j < NMIC; j++) t -= M[i][j] * z[j];
        z[i] = t / M[i][i];
    }
    return 1;
}

static void delay_and_sum(const X1BF *s, int k, double angle, cplx w[NMIC]) {
    cplx a[NMIC];
    steering(s, k, angle, a);
    for (int m = 0; m < NMIC; m++) w[m] = a[m] / NMIC;
}
static void high_band(const X1BF *s, int k, double angle, cplx w[NMIC]);

#ifndef HIGH_MODE
#define HIGH_MODE 1
#endif
/* Above band_hi there is no spatial filtering worth having (the array aliases), and summing mics cancels treble
 * whenever the steering is a few degrees off. Measured on recordings from the front and +-56 deg, 1.2..6 kHz
 * minus <1.2 kHz relative to one mic: 4-mic delay-and-sum -1.4/-0.9/-3.2 dB (voice sounded muffled), steered
 * 36 mm pair -1.4/-0.5/-1.3, one mic -0.3/+1.1/+1.5. So: one mic (mic 1, x = -55 mm). DeepFilterNet after
 * this handles noise in that range. HIGH_MODE 0 and 2 keep the other two for comparison. */
static void high_band(const X1BF *s, int k, double angle, cplx w[NMIC]) {
#if HIGH_MODE == 0
    delay_and_sum(s, k, angle, w);
#elif HIGH_MODE == 1
    (void)s; (void)k; (void)angle;
    for (int m = 0; m < NMIC; m++) w[m] = 0;
    w[1] = 1;
#else
    cplx a[NMIC];
    steering(s, k, angle, a);
    for (int m = 0; m < NMIC; m++) w[m] = 0;
    /* Crossfade between the left pair (mics 0,1) and the right pair (2,3) over -15..15 deg. */
    double g = angle <= -15 ? 0 : angle >= 15 ? 1 : (angle + 15) / 30;
    w[0] = a[0] * (1 - g) / 2; w[1] = a[1] * (1 - g) / 2;
    w[2] = a[2] * g / 2;       w[3] = a[3] * g / 2;
#endif
}

static void update_weights(X1BF *s, int k, double angle, double loading) {
    double f = k * s->fs / N;
    if (f > band_hi) { high_band(s, k, angle, s->w[k]); return; }
    if (f < band_lo || s->noise_frames < 40) { delay_and_sum(s, k, angle, s->w[k]); return; }
    cplx a[NMIC], z[NMIC], A[NMIC][NMIC];
    steering(s, k, angle, a);
    double tr = 0;
    for (int m = 0; m < NMIC; m++) tr += creal(s->R[k][m][m]);
    double delta = loading * tr / NMIC + 1e-12;
    /* White-noise gain limit: |w|^2 <= 10x delay-and-sum's (1/NMIC), i.e. at most ~10 dB worse WNG. */
    const double wng_max = wng_factor / NMIC;
    for (int tries = 0; tries < 6; tries++, delta *= 4) {
        for (int i = 0; i < NMIC; i++)
            for (int j = 0; j < NMIC; j++) A[i][j] = s->R[k][i][j] + (i == j ? delta : 0);
        if (!solve4(A, a, z)) continue;
        cplx den = 0;
        for (int m = 0; m < NMIC; m++) den += conj(a[m]) * z[m];
        if (cabs(den) < 1e-300) continue;
        double n2 = 0;
        for (int m = 0; m < NMIC; m++) { cplx wm = z[m] / conj(den); n2 += creal(wm * conj(wm)); }
        if (n2 <= wng_max) {
            for (int m = 0; m < NMIC; m++) s->w[k][m] = z[m] / conj(den);
            return;
        }
    }
    delay_and_sum(s, k, angle, s->w[k]);
}

/* Talker tracking, like Fortemedia's "voice tracking" (RTMICAR_17AA2293.dat gives a +-50/60 deg sector):
 * on frames louder than 3x the noise floor, SRP-PHAT over -60..60 deg (300..3000 Hz) finds the loudest
 * direction; when its peak stands out, the steering direction moves a quarter of the way toward it per frame
 * (5.3 ms), so it settles in about 0.1 s and doesn't jump on a single noisy frame. */
#define TRACK_MAX 60.0
#define TRACK_STEP 2.5
static void track_talker(X1BF *s, cplx (*X)[N]) {
    enum { NA = (int)(2 * TRACK_MAX / TRACK_STEP) + 1 };
    double sum = 0, best = -1;
    int bi = 0;
    for (int ai = 0; ai < NA; ai++) {
        double th = -TRACK_MAX + ai * TRACK_STEP, p = 0;
        for (int k = 0; k < NBIN; k++) {
            double f = k * s->fs / N;
            if (f < 300 || f > 3000) continue;
            cplx a[NMIC], b = 0;
            steering(s, k, th, a);
            for (int m = 0; m < NMIC; m++) {
                double mag = cabs(X[m][k]);
                if (mag > 1e-20) b += conj(a[m]) * X[m][k] / mag;
            }
            p += creal(b * conj(b));
        }
        sum += p;
        if (p > best) { best = p; bi = ai; }
    }
    if (best > 1.15 * sum / NA)
        s->track_deg += 0.25 * ((-TRACK_MAX + bi * TRACK_STEP) - s->track_deg);
}

static void process_frame(X1BF *s, float *outhop, double angle, int adaptive, double loading, double dir_thr,
                          int track) {
    cplx (*X)[N] = s->X;
    for (int m = 0; m < NMIC; m++) {
        for (int i = 0; i < N; i++) X[m][i] = s->in[m][i] * s->win[i];
        fft(X[m], 0);
    }
    if (!s->frozen && (angle != s->angle_deg || adaptive != s->adaptive_was)) {
        for (int k = 0; k < NBIN; k++) delay_and_sum(s, k, angle, s->w[k]);
        s->angle_deg = angle;
        s->adaptive_was = adaptive;
        s->track_deg = s->steer_built = angle;
    }
    /* Steering direction: the tracked talker, or the fixed Angle control when tracking is off. */
    double steer = track ? s->track_deg : angle;
    /* Frames to learn the noise covariance from. Two tests on the steered delay-and-sum beam:
     *  - quiet: beam energy (200..4000 Hz) under 3x a tracked noise floor (pauses, room noise);
     *  - off-axis: what is left after removing the beam component from each mic (300..3000 Hz), relative
     *    to the beam. Speech from the steered direction reaches all mics alike and leaves little: measured
     *    on this laptop, front speech p90 0.07, speech from +-56 deg p10 0.09..0.2. "Steered" is the
     *    tracked talker direction, so a talker who moves within the sector isn't learnt as noise. */
    double e = 0, eb = 0, er = 0;
    for (int k = 0; k < NBIN; k++) {
        double f = k * s->fs / N;
        if (f < 200 || f > 4000) continue;
        cplx a[NMIC], ds = 0;
        steering(s, k, steer, a);
        for (int m = 0; m < NMIC; m++) ds += conj(a[m]) * X[m][k];
        ds /= NMIC;
        e += creal(ds * conj(ds));
        if (f >= 300 && f <= 3000) {
            eb += creal(ds * conj(ds));
            for (int m = 0; m < NMIC; m++) { cplx r = X[m][k] - ds * a[m]; er += creal(r * conj(r)); }
        }
    }
    if (s->noise_floor <= 0 || e < s->noise_floor) s->noise_floor = s->noise_floor <= 0 ? e : 0.7 * s->noise_floor + 0.3 * e;
    else s->noise_floor *= 1.003; /* rises about 2.4 dB/s while speech or louder noise continues */
    double ratio = er / (NMIC * eb + 1e-30);
    int noise_only = e < 3.0 * s->noise_floor || ratio > dir_thr;
    if (track && !s->frozen && e >= 3.0 * s->noise_floor) track_talker(s, X);
    if (adaptive && noise_only && !s->frozen) {
        const double alpha = 0.97; /* ~0.18 s time constant at 48 kHz / 256 hop */
        for (int k = 0; k < NBIN; k++)
            for (int i = 0; i < NMIC; i++)
                for (int j = 0; j < NMIC; j++)
                    s->R[k][i][j] = alpha * s->R[k][i][j] + (1 - alpha) * X[i][k] * conj(X[j][k]);
        s->noise_frames++;
    }
    if (adaptive && !s->frozen)
        for (int k = 0; k < NBIN; k++) update_weights(s, k, steer, loading);
    else if (!s->frozen && fabs(steer - s->steer_built) > 0.25) {
        for (int k = 0; k < NBIN; k++) delay_and_sum(s, k, steer, s->w[k]);
        s->steer_built = steer;
    }
    cplx *Y = s->Y;
    for (int k = 0; k < NBIN; k++) {
        cplx y = 0;
        for (int m = 0; m < NMIC; m++) y += conj(s->w[k][m]) * X[m][k];
        Y[k] = y;
        if (k > 0 && k < N / 2) Y[N - k] = conj(y);
    }
    fft(Y, 1);
    for (int i = 0; i < N; i++) s->acc[i] += creal(Y[i]) * s->win[i];
    for (int i = 0; i < HOP; i++) outhop[i] = (float)s->acc[i];
    memmove(s->acc, s->acc + HOP, (N - HOP) * sizeof(double));
    memset(s->acc + N - HOP, 0, HOP * sizeof(double));
    for (int m = 0; m < NMIC; m++) memmove(s->in[m], s->in[m] + HOP, (N - HOP) * sizeof(float));
}

static X1BF *x1bf_new(double fs) {
    X1BF *s = calloc(1, sizeof(X1BF));
    if (!s) return NULL;
    s->fs = fs;
    for (int i = 0; i < N; i++) s->win[i] = sqrt(0.5 - 0.5 * cos(2 * M_PI * i / N)); /* sqrt periodic Hann */
    for (int k = 0; k < NBIN; k++)
        for (int m = 0; m < NMIC; m++) s->R[k][m][m] = 1e-9;
    s->angle_deg = 1e9;
    s->adaptive_was = -1;
    return s;
}

/* Push n samples per mic (in[m][i]), write n output samples. */
static void x1bf_run(X1BF *s, const float *const in[NMIC], float *out, unsigned long n,
                     double angle, int adaptive, double loading, double dir_thr, int track) {
    for (unsigned long i = 0; i < n; i++) {
        for (int m = 0; m < NMIC; m++) s->in[m][N - HOP + s->count] = in[m][i];
        out[i] = s->out_ready[s->count];
        if (++s->count == HOP) {
            process_frame(s, s->out_ready, angle, adaptive, loading, dir_thr, track);
            s->count = 0;
        }
    }
}

#ifdef X1BF_CLI
#include <stdio.h>
/* Normal: 4ch float32 in -> 1ch out. "split": 12ch in (mix, target, interference, 4 each) -> 3ch out;
 * weights adapt on the mix and are applied unchanged to target and interference. */
int main(int argc, char **argv) {
    double fs = argc > 1 ? atof(argv[1]) : 48000, angle = argc > 2 ? atof(argv[2]) : 0;
    int adaptive = argc > 3 ? atoi(argv[3]) : 1, split = argc > 4 && !strcmp(argv[4], "split");
    int nin = split ? 3 * NMIC : NMIC, nst = split ? 3 : 1;
    if (argc > 7) wng_factor = atof(argv[7]);
    X1BF *s[3];
    for (int i = 0; i < nst; i++) s[i] = x1bf_new(fs);
    for (int i = 1; i < nst; i++) s[i]->frozen = 1;
    float buf[3 * NMIC * HOP], ch[3][NMIC][HOP], out[3][HOP], ob[3 * HOP];
    while (fread(buf, sizeof(float) * nin, HOP, stdin) == HOP) {
        for (int i = 0; i < HOP; i++)
            for (int c = 0; c < nin; c++) ch[c / NMIC][c % NMIC][i] = buf[i * nin + c];
        for (int st = 0; st < nst; st++) {
            if (st > 0) memcpy(s[st]->w, s[0]->w, sizeof s[0]->w);
            const float *in[NMIC] = { ch[st][0], ch[st][1], ch[st][2], ch[st][3] };
            x1bf_run(s[st], in, out[st], HOP, angle, adaptive, argc > 6 ? atof(argv[6]) : 0.003,
                     argc > 5 ? atof(argv[5]) : 0.1, argc > 8 ? atoi(argv[8]) : 1);
        }
        for (int i = 0; i < HOP; i++)
            for (int st = 0; st < nst; st++) ob[i * nst + st] = out[st][i];
        fwrite(ob, sizeof(float), HOP * nst, stdout);
    }
    return 0;
}
#else
#include <ladspa.h>

enum { P_IN0, P_IN1, P_IN2, P_IN3, P_OUT, P_ANGLE, P_ADAPTIVE, P_LOADING, P_DIRTHR, P_TRACK, P_COUNT };

static LADSPA_Handle instantiate(const LADSPA_Descriptor *d, unsigned long fs) { (void)d; return x1bf_new((double)fs); }
static void connect_port(LADSPA_Handle h, unsigned long p, LADSPA_Data *data) {
    X1BF *s = h;
    if (p <= P_IN3) s->port_in[p] = data;
    else if (p == P_OUT) s->port_out = data;
    else if (p == P_ANGLE) s->port_angle = data;
    else if (p == P_ADAPTIVE) s->port_adaptive = data;
    else if (p == P_LOADING) s->port_loading = data;
    else if (p == P_DIRTHR) s->port_dirthr = data;
    else if (p == P_TRACK) s->port_track = data;
}
static void run(LADSPA_Handle h, unsigned long n) {
    X1BF *s = h;
    double angle = s->port_angle ? *s->port_angle : 0;
    int adaptive = s->port_adaptive ? *s->port_adaptive > 0.5f : 1;
    double loading = s->port_loading ? *s->port_loading : 0.003;
    double dir_thr = s->port_dirthr ? *s->port_dirthr : 0.1;
    int track = s->port_track ? *s->port_track > 0.5f : 1;
    x1bf_run(s, s->port_in, s->port_out, n, angle, adaptive, loading, dir_thr, track);
}
static void cleanup(LADSPA_Handle h) { free(h); }

static const LADSPA_PortDescriptor port_desc[P_COUNT] = {
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO, LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO, LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL, LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL, LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
};
static const char *const port_names[P_COUNT] = {
    "In 1", "In 2", "In 3", "In 4", "Out", "Angle", "Adaptive", "Loading", "Direction threshold", "Track",
};
static const LADSPA_PortRangeHint port_hints[P_COUNT] = {
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE | LADSPA_HINT_DEFAULT_0, -60, 60 },
    { LADSPA_HINT_TOGGLED | LADSPA_HINT_DEFAULT_1, 0, 1 },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE | LADSPA_HINT_DEFAULT_LOW, 0.001, 1 },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE | LADSPA_HINT_DEFAULT_LOW, 0.01, 1 },
    { LADSPA_HINT_TOGGLED | LADSPA_HINT_DEFAULT_1, 0, 1 },
};
static const LADSPA_Descriptor desc = {
    .UniqueID = 0x58314246, /* "X1BF" */
    .Label = "x1_beamformer",
    .Properties = LADSPA_PROPERTY_HARD_RT_CAPABLE,
    .Name = "X1 Carbon 7th 4-mic MVDR beamformer",
    .Maker = "nixos-config",
    .Copyright = "None",
    .PortCount = P_COUNT,
    .PortDescriptors = port_desc,
    .PortNames = port_names,
    .PortRangeHints = port_hints,
    .instantiate = instantiate,
    .connect_port = connect_port,
    .run = run,
    .cleanup = cleanup,
};
const LADSPA_Descriptor *ladspa_descriptor(unsigned long i) { return i == 0 ? &desc : NULL; }
#endif
