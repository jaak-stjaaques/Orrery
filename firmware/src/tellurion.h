/* SPDX-License-Identifier: GPL-3.0-only */
/* TELLURION's sound. Everything here runs in the audio interrupt (or is set up for it by the main loop).
 *
 *   THE SKY        up to five planets go round a sun. SEL starts and stops the clockwork; hold SEL and every planet
 *                  goes back to its START: they all line up at once. The sky turns at the tempo (SPEED: slower or
 *                  faster than it); while PLAY runs, it keeps to PLAY's beats.
 *   A PLANET       rings a note each time it passes in front of you (the front of its orbit): its ORBIT (how many
 *                  beats it takes to go round) is its rhythm; its DISTANCE from the sun its note, on the scale (the
 *                  farther, the lower); its MASS how loud it rings and for how long; START where it begins. Planets
 *                  of different ORBITs make slow polyrhythms. KEPLER: the orbit follows the distance, as in the real
 *                  sky (far planets go round slowly), and the sky never quite repeats.
 *   CONJUNCTIONS   when one planet overtakes another, the two stand in line with the sun: both ring at once, harder
 *                  and brighter (LINE UP: how hard; 0, not at all), a chord. The sun flares (GLOW); three or more at
 *                  once: a grand conjunction.
 *   THE SUN        a deep drone on the key's note, two octaves under the planets. It glows when planets line up.
 *   THE COMET      the keys, the ARP and the SEQ: your own voice, flying through the sky, with a GLIDE and a TAIL.
 *   THE SOUND      phase distortion, as Casio's CZ synths did it: a sine wave bent out of shape. Eight WAVEs (SAW,
 *                  SQUARE, PULSE, DOUBLE SINE, SAW PULSE and three RESOnant ones); DCW how far it is bent at the
 *                  strike, DCW FALL how fast it straightens out as the note rings. One WAVE for each planet, the sun
 *                  and the comet.
 *   THE SPACE      a reverb and a tempo echo, in parallel after the voices. Each planet sounds where it is: as it
 *                  goes round, it moves from left to right and back.
 *   THE LIMITER    last: a DC blocker, a smooth peak limiter, clean up to a soft shoulder under the ceiling.
 *
 * Every number is an integer (no FPU): pitches in 1/256 semitone (Q8), levels Q15 (32768 = 1.0), the planets' places
 * as a 32-bit phase (2^32 a turn). The control rate is a block of 16 frames; the voices run at the full 44.1 kHz. */
#include "tellurion_tables.h"

#define SUB 16u
#define Q15 32767
#define NP 5u                                   /* planets */
#define V_COMET NP                              /* (voices: 0..4 the planets, 5 the comet, 6 the sun) */
#define V_SUN (NP + 1u)
#define NV (NP + 2u)
#define ECHO_N 65536u                           /* 1.49 s */
#define QUARTER_TURN 0x40000000u

#ifdef DINGHY_HOST
#define POOL
#else
#define POOL __attribute__((section(".pool")))
#endif

static inline int32_t sinq(uint32_t ph)         /* 2^32 a cycle -> -32767..32767 */
{
    uint32_t i = ph >> 22, f = (ph >> 6) & 0xFFFFu;
    int32_t a = sine1k[i], b = sine1k[i + 1u];
    return a + (((b - a) * (int32_t)f) >> 16);
}
static inline int32_t cosq(uint32_t ph) { return sinq(ph + QUARTER_TURN); }
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int32_t mul15(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 15); }
static inline int32_t softq(int32_t v)          /* tanh-like, Q15 in (+-4.0 = +-131072) -> Q15 out (+-32767) */
{
    v = clampi(v, -131072, 131071) + 131072;
    uint32_t i = (uint32_t)v >> 8, f = (uint32_t)v & 255u;
    int32_t a = soft_tab[i], b = soft_tab[i + 1u];
    return a + (((b - a) * (int32_t)f) >> 8);
}
static uint32_t rnd_next(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s >> 16; }   /* 0..65535 */

static uint32_t pitch_inc(int32_t p)            /* a pitch (Q8 semitones) -> the phase step a 44.1 kHz frame */
{
    p = clampi(p, 0, 135 * 256);
    uint32_t oct = (uint32_t)p / 3072u, r = (uint32_t)p - oct * 3072u, i = r >> 2, f = r & 3u;
    uint32_t a = exp2_q30[i], ratio = a + (((exp2_q30[i + 1u] - a) * f) >> 2);
    return (uint32_t)(((uint64_t)INC_NOTE0 * ratio) >> 30) << oct;
}
static uint32_t pitch_hz_q8(int32_t p)          /* a pitch -> Hz (Q8) */
{
    p = clampi(p, 0, 127 * 256 + 255);
    uint32_t n = (uint32_t)p >> 8, f = (uint32_t)p & 255u;
    return (uint32_t)(((uint64_t)hz_q8[n] * exp2_q30[f >> 2]) >> 30);
}

/* ============================================================================ the main loop's settings (published) */
enum { W_SAW, W_SQUARE, W_PULSE, W_DOUBLE, W_SAWPULSE, W_RESO_SAW, W_RESO_TRI, W_RESO_TRAP, WAVES };
static const char *const wave_names[WAVES] = {"SAW", "SQUARE", "PULSE", "DOUBLE SINE", "SAW PULSE", "RESO SAW",
                                              "RESO TRIANGLE", "RESO TRAPEZOID"};

enum { LT_VIBRATO, LT_TIMBRE, LT_ORBITS, LT_SUN, LFO_TARGETS };
static const char *const lfo_target_names[LFO_TARGETS] = {"VIBRATO", "TIMBRE", "ORBITS", "SUN"};
enum { LS_SINE, LS_TRIANGLE, LS_SQUARE, LS_RANDOM, LFO_SHAPES };
static const char *const lfo_shape_names[LFO_SHAPES] = {"SINE", "TRIANGLE", "SQUARE", "RANDOM"};

/* the sky */
static volatile uint32_t sky_on;                /* SEL: the clockwork turns (not at power-on) */
static int32_t sun_wake;                        /* the sun is silent until the sky first turns, then fades in */
static volatile uint32_t sky_reset;             /* the main loop sets it (hold SEL): every planet to its START */
static volatile uint32_t p_hit;                 /* the main loop: ring these planets now (a bit each) */
static volatile uint32_t nplanets = 3;          /* PLANETS: how many are in the sky */
static volatile uint32_t beat_inc;              /* beats a frame, Q32 (the tempo: BPM x 2^32 / 2646000) */
static volatile uint32_t p_rate[NP];            /* each planet's turns a beat, Q24 (SPEED in it) */
static volatile uint32_t p_tick_rate[NP];       /* the same in turns a MIDI clock tick (24 a beat), Q32 */
static volatile uint32_t p_start[NP];           /* START: where it is at the start, 2^32 a turn (0: in front of you) */
static volatile int32_t p_pitch[NP];            /* its note (Q8, the scale in it) */
static volatile int32_t p_level[NP];            /* MASS: how loud (Q15) */
static volatile int32_t p_fall[NP];             /* MASS and RING: its ring's fall a block (Q24) */
static volatile uint32_t p_wave[NP];
static volatile int32_t lineup_q15 = 20000;     /* LINE UP: how hard a conjunction rings (0: it does not) */
/* the notes */
static volatile int32_t atk_step = 8000;        /* ATTACK: the rise a block, Q15 */
static volatile int32_t dcw_q15 = 20000;        /* DCW: how far the wave is bent at the strike */
static volatile int32_t dcw_fall = 16000000;    /* DCW FALL: the bend's fall a block (Q24) */
/* the sun */
static volatile int32_t sun_lvl = 6000, sun_glow_amt = 16000, sun_bright = 4000;
static volatile int32_t sun_swell_fall = 16700000;   /* SWELL: the glow's fall a block (Q24) */
static volatile int32_t sun_pitch = 36 * 256;
static volatile uint32_t sun_wave = W_SAW;
/* the comet */
static volatile int32_t comet_lvl = 20000, comet_glide = Q15, comet_tail = 0, comet_bright = 16000;
static volatile int32_t comet_rel_fall = 16000000;
static volatile uint32_t comet_wave = W_SAW;
/* LFO, FX, level */
static volatile uint32_t lfo_inc, lfo_on_now;
static volatile int32_t lfo_depth_q15, lfo_target, lfo_shape;
static volatile int32_t rev_size_q15 = 16000, rev_mix_q15 = 9000;
static volatile int32_t echo_len = 22050, echo_fb_q15, echo_mix_q15;
static volatile int32_t level_q15 = 26000;
static volatile uint32_t fx_bpm = 120;

/* for the screen (and MIDI out) */
static volatile uint32_t p_ph_pub[NP];          /* where each planet is */
static volatile int32_t p_env_pub[NP];          /* how loud it rings now */
static volatile uint32_t p_strikes[NP];         /* counts its strikes (the main loop sends MIDI on a change) */
static volatile uint32_t conj_mask_pub;         /* the last conjunction's pairs: a bit each (pair_bit) */
static volatile int32_t glow_pub;               /* the sun's glow, Q15 */
static volatile uint32_t conj_count, grand_count;   /* conjunctions so far, grand ones */
static volatile int32_t comet_pub = -1;         /* the comet's pitch now (-1: silent) */
static volatile int32_t out_lev_pub, lim_pub = Q15;
static volatile uint32_t lfo_ph_pub;

/* the pairs of planets: 0-1, 0-2, ... 3-4 (a bit each) */
static uint32_t pair_bit(uint32_t i, uint32_t j)
{
    if (i > j) { uint32_t t = i; i = j; j = t; }
    static const uint8_t base[NP] = {0, 4, 7, 9, 10};
    return 1u << (base[i] + j - i - 1u);
}

/* ======================================================================================= the notes (queue) */
enum { EV_OFF, EV_ON, EV_ALL_OFF };
typedef struct { uint8_t type, note; int16_t pitch; } nev_t;   /* pitch Q8 (the scale already in it) */
#define NQ 64u
static nev_t nq[NQ];
static volatile uint32_t nq_w, nq_r;
static void ev_send(uint8_t type, uint8_t note, int32_t pitch)   /* (the main loop) */
{
    if (nq_w - nq_r >= NQ) return;
    nev_t e = {type, note, (int16_t)pitch};
    nq[nq_w % NQ] = e;
    nq_w++;
}
static void note_send(uint8_t on, uint8_t note, int32_t pitch, int32_t vel)   /* (on 2 = all off) */
{
    (void)vel;
    ev_send(on == 2u ? EV_ALL_OFF : on ? EV_ON : EV_OFF, note, pitch);
}

/* ============================================================================================== the voices */
typedef struct {
    uint32_t ph, ph2;                           /* the wave's phase (ph2: the comet's tail) */
    int32_t pitch;                              /* Q8 */
    int32_t amp;                                /* Q15, as last block left it */
} voice_t;
static voice_t vo[NV];

/* ---- the planets */
static struct {
    uint32_t ph;                                /* where it is: 0 = in front of you */
    uint32_t travel;                            /* how far it went since it last rang (no double strikes) */
    int32_t env, bend;                          /* its ring (Q15) and its wave's bend (Q24) */
    int32_t peak;                               /* the ring's top: a conjunction rings harder */
    uint8_t rising, pad[3];
} pl[NP];
static int32_t glow;                            /* the sun's glow, Q15 */
static int32_t sun_bend;                        /* the sun's bend (the glow brightens it) */

static void strike(uint32_t i, int32_t accent)
{
    pl[i].rising = 1;
    pl[i].peak = accent;
    pl[i].bend = 1 << 24;
    pl[i].travel = 0;
    p_strikes[i]++;
}

/* ---- the comet: one voice, the newest key on top of the held ones */
static struct {
    uint8_t gate, note, pad[2];
    int32_t target;                             /* the note it flies to (Q8) */
    int32_t env, bend;
} cm;
static uint8_t stack[16], stack_n;
static int16_t stack_pitch[128];

static void comet_go(uint8_t note, int32_t pitch)
{
    cm.target = clampi(pitch, 12 * 256, 116 * 256);
    if (!cm.gate && cm.env < 200) vo[V_COMET].pitch = cm.target;   /* (from silence: no glide) */
    cm.note = note;
    cm.gate = 1;
    cm.bend = 1 << 24;
}
static void stack_remove(uint8_t note)
{
    for (uint8_t i = 0; i < stack_n; i++)
        if (stack[i] == note) { for (uint8_t j = i; j + 1u < stack_n; j++) stack[j] = stack[j + 1u]; stack_n--; return; }
}
static void comet_note_on(uint8_t note, int32_t pitch)
{
    note &= 127u;
    stack_remove(note);
    if (stack_n < 16u) stack[stack_n++] = note;
    stack_pitch[note] = (int16_t)pitch;
    comet_go(note, pitch);
}
static void comet_note_off(uint8_t note)
{
    note &= 127u;
    uint8_t was_top = stack_n && stack[stack_n - 1u] == note;
    stack_remove(note);
    if (!was_top) return;
    if (stack_n) { uint8_t n = stack[stack_n - 1u]; cm.target = stack_pitch[n]; cm.note = n; return; }   /* (legato) */
    cm.gate = 0;
}
static void comet_all_off(void) { stack_n = 0; cm.gate = 0; }

/* (the ARP and the SEQ call these) */
static void voice_on(uint8_t note, int32_t pitch, int32_t vel) { (void)vel; comet_note_on(note, pitch); }
static void voice_off(uint8_t note) { comet_note_off(note); }

/* ---- the ARP (in the ISR: on the clock's ticks while it runs, else on its own grid at the tempo) */
enum { AP_UP, AP_DOWN, AP_UPDOWN, AP_RANDOM, AP_ORDER, ARP_PATTERNS };
static const char *const arp_pattern_names[ARP_PATTERNS] = {"UP", "DOWN", "UP DOWN", "RANDOM", "AS PLAYED"};
static const uint8_t arp_div[] = {24, 16, 12, 8, 6, 4, 3};      /* ticks of 24 a quarter */
static const char *const arp_rate_names[] = {"1/4", "1/4 T", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"};
#define ARP_RATES (sizeof arp_div)
#define HELD_MAX 16u
static struct { uint8_t note[HELD_MAX]; int16_t pitch[HELD_MAX]; uint8_t n; } held_pub;   /* as played (main loop) */
static volatile uint32_t held_seq;
static volatile uint32_t arp_on, arp_pattern, arp_rate = 4, arp_octaves = 1, arp_gate_q8 = 128;
static uint32_t arp_pos, arp_rnd = 0x2545F491u, arp_grid, arp_last_clk = ~0u, arp_gate_left;
static uint8_t arp_note_on, arp_sounding;
static volatile int32_t arp_step_pub = -1;

static void arp_fire(void)
{
    uint8_t n = held_pub.n;
    if (arp_note_on) { voice_off(arp_sounding); arp_note_on = 0; }
    if (!n) return;
    uint8_t idx[HELD_MAX];                      /* the held notes, low to high (or as played) */
    for (uint8_t i = 0; i < n; i++) idx[i] = i;
    if (arp_pattern != AP_ORDER)
        for (uint8_t i = 1; i < n; i++) { uint8_t t = idx[i]; int8_t j = (int8_t)i - 1;
            while (j >= 0 && held_pub.pitch[idx[j]] > held_pub.pitch[t]) { idx[j + 1] = idx[j]; j--; } idx[j + 1] = t; }
    uint32_t oct = arp_octaves ? arp_octaves : 1u, len = n * oct, i;
    switch (arp_pattern) {
    case AP_DOWN: i = len - 1u - arp_pos % len; break;
    case AP_UPDOWN: { uint32_t per = len > 1u ? 2u * len - 2u : 1u, p = arp_pos % per; i = p < len ? p : per - p; break; }
    case AP_RANDOM: i = rnd_next(&arp_rnd) % len; break;
    default: i = arp_pos % len; break;
    }
    arp_pos++;
    uint8_t k = idx[i % n];
    int32_t pitch = held_pub.pitch[k] + (int32_t)(i / n) * 3072;
    arp_sounding = (uint8_t)clampi(held_pub.note[k] + (int32_t)(i / n) * 12, 0, 127);
    voice_on(arp_sounding, pitch, 0);
    arp_note_on = 1;
    arp_step_pub = (int32_t)i;
}

/* ---- the SEQ: 32 steps, a note each (0 = a rest), played while the transport runs */
#define SEQ_MAX 32u
static struct { uint8_t note[SEQ_MAX]; uint8_t n; } seq;   /* (the main loop writes; the ISR reads) */
static volatile uint32_t seq_rate = 4, seq_gate_q8 = 160;
static volatile int32_t seq_step_pub = -1;
static uint8_t seq_note_on, seq_sounding;
static uint32_t seq_gate_left, seq_last_step = ~0u;
static int32_t seq_pitch_of(uint8_t note);      /* (the scale: dinghy.c) */

static void seq_arp_block(uint32_t n)
{
    uint32_t bpm = fx_bpm ? fx_bpm : 120u;
    uint32_t step_frames = 110250u * arp_div[arp_rate % ARP_RATES] / bpm;   /* 44100 x 60 / 24 / bpm x ticks */
    uint8_t tick = 0;
    if (clk_run) {
        uint32_t t = clk_tick / arp_div[arp_rate % ARP_RATES];
        if (t != arp_last_clk) { arp_last_clk = t; tick = 1; arp_grid = 0; } else arp_grid += n;
    } else {
        arp_last_clk = ~0u;
        arp_grid += n;
        if (arp_grid >= step_frames) { arp_grid -= step_frames; if (arp_grid >= step_frames) arp_grid = 0; tick = 1; }
    }
    static uint8_t had_notes;
    uint8_t notes = held_pub.n != 0 && arp_on;
    if (notes && !had_notes) { arp_pos = 0; arp_fire(); arp_gate_left = step_frames * arp_gate_q8 >> 8; tick = 0; }
    if (!notes && had_notes && arp_note_on) { voice_off(arp_sounding); arp_note_on = 0; arp_step_pub = -1; }
    had_notes = notes;
    if (notes && tick) { arp_fire(); arp_gate_left = step_frames * arp_gate_q8 >> 8; }
    if (arp_note_on) { if (arp_gate_left > n) arp_gate_left -= n; else { voice_off(arp_sounding); arp_note_on = 0; } }

    /* the SEQ */
    if (clk_run && seq.n) {
        uint32_t per = arp_div[seq_rate % ARP_RATES], abs = clk_tick / per, s = abs % seq.n;
        if (abs != seq_last_step) {
            seq_last_step = abs;
            if (seq_note_on) { voice_off(seq_sounding); seq_note_on = 0; }
            seq_step_pub = (int32_t)s;
            if (seq.note[s]) {
                seq_sounding = seq.note[s];
                voice_on(seq_sounding, seq_pitch_of(seq_sounding), 0);
                seq_note_on = 1;
                seq_gate_left = 110250u * per / bpm * seq_gate_q8 >> 8;
            }
        }
        if (seq_note_on) { if (seq_gate_left > n) seq_gate_left -= n; else { voice_off(seq_sounding); seq_note_on = 0; } }
    } else {
        if (seq_note_on) { voice_off(seq_sounding); seq_note_on = 0; }
        seq_step_pub = -1;
        seq_last_step = ~0u;
    }
}

/* ============================================================================================== the LFO */
static uint32_t lfo_ph, lfo_rnd = 0x1234567u;
static int32_t lfo_hold, lfo_prev_half;
static int32_t lfo_value(uint32_t ph)           /* -32767 .. 32767 */
{
    switch (lfo_shape) {
    case LS_TRIANGLE: { int32_t t = (int32_t)(ph >> 16); return t < 32768 ? t * 2 - 32767 : (65535 - t) * 2 - 32767; }
    case LS_SQUARE: return ph < 0x80000000u ? 32767 : -32767;
    case LS_RANDOM:
        if ((int32_t)(ph >> 31) != lfo_prev_half) { lfo_prev_half = (int32_t)(ph >> 31); lfo_hold = (int32_t)rnd_next(&lfo_rnd) - 32768; }
        return lfo_hold;
    default: return sinq(ph);
    }
}

/* ============================================================================================ phase distortion
 * As the CZ: a cosine read through a bent phase. With no bend every wave is a plain sine; the more bend, the further
 * the phase is pushed out of shape and the brighter the wave. A voice's numbers for one block, then one sample at a
 * time. */
typedef struct {
    uint32_t inc, inc2;
    int32_t k, s1, s2;                          /* SAW and SAW PULSE: the knee and the slopes either side of it */
    int32_t m, sm;                              /* SQUARE, PULSE, SAW PULSE: the part of the cycle that moves, its slope */
    int32_t d;                                  /* the bend, Q15 */
    uint32_t r_q8;                              /* RESO: the resonance, times the pitch (Q8) */
    int32_t amp0, amp_step, tail;
    int32_t gl, gr;                             /* its place, left and right (Q15) */
    uint8_t wave, pad[3];
} vblock_t;

static void pd_setup(vblock_t *vb, voice_t *v, uint32_t wave, int32_t d, int32_t amp)
{
    int32_t p = v->pitch;
    wave %= WAVES;
    vb->inc = pitch_inc(p);
    vb->wave = (uint8_t)wave;
    if (p > 84 * 256) d = mul15(d, clampi(Q15 - (p - 84 * 256) * 5, 0, Q15));   /* (high notes bend less: no aliasing) */
    d = clampi(d, 0, Q15);
    vb->d = d;
    int32_t k = 16384 - (int32_t)(((int64_t)d * 16000) >> 15);   /* (the knee: half the cycle .. 1/85th of it) */
    vb->k = k;
    vb->s1 = (int32_t)((16384u << 15) / (uint32_t)k);
    vb->s2 = (int32_t)((16384u << 15) / (uint32_t)(32768 - k));
    int32_t m = wave == W_SAWPULSE ? 32767 - (d >> 1) : wave == W_PULSE ? 32767 - (int32_t)(((int64_t)d * 30000) >> 15)
                                   : 32767 - (int32_t)(((int64_t)d * 31000) >> 15);
    vb->m = m;
    vb->sm = (int32_t)((32768u << 15) / (uint32_t)m);
    vb->r_q8 = 256u + (uint32_t)(((int64_t)d * 15 * 256) >> 15);
    vb->amp0 = v->amp;
    vb->amp_step = (amp - v->amp) / (int32_t)SUB;
    v->amp = amp;
    vb->tail = 0;
    vb->gl = vb->gr = 23170;
}

static inline int32_t knee_map(const vblock_t *vb, int32_t f)   /* SAW: f (Q15 of the cycle) -> the bent phase */
{
    return f < vb->k ? (int32_t)(((int64_t)f * vb->s1) >> 15) : 16384 + (int32_t)(((int64_t)(f - vb->k) * vb->s2) >> 15);
}

static inline int32_t pd_wave(const vblock_t *vb, uint32_t ph)
{
    int32_t f = (int32_t)(ph >> 17), w;          /* f: 0 .. 32767 over the cycle */
    switch (vb->wave) {
    case W_SAW: w = knee_map(vb, f); break;
    case W_SQUARE: {                            /* each half: a quick turn, then flat */
        int32_t h = f >> 14, u = (f & 16383) << 1;
        int32_t t = u < vb->m ? (int32_t)(((int64_t)u * vb->sm) >> 15) : 32768;
        if (t > 32768) t = 32768;
        w = (h << 14) + (t >> 1);
        break;
    }
    case W_PULSE: {                             /* one quick cycle, then flat */
        int32_t t = f < vb->m ? (int32_t)(((int64_t)f * vb->sm) >> 15) : 32768;
        w = t > 32768 ? 32768 : t;
        break;
    }
    case W_DOUBLE:                              /* the phase wobbled twice a cycle: two humps */
        w = f + (int32_t)(((int64_t)mul15(sinq((uint32_t)f << 18), vb->d) * 5215) >> 15);
        break;
    case W_SAWPULSE: {                          /* a saw, squeezed into the first part of the cycle, then flat */
        int32_t g = f < vb->m ? (int32_t)(((int64_t)f * vb->sm) >> 15) : 32767;
        w = knee_map(vb, g > 32767 ? 32767 : g);
        break;
    }
    default: {                                  /* RESO: a faster cosine, restarted each cycle, under a window */
        uint32_t c = (uint32_t)(((uint64_t)ph * vb->r_q8) >> 8);
        int32_t win = vb->wave == W_RESO_SAW ? 32767 - f : vb->wave == W_RESO_TRI ? (f < 16384 ? f * 2 : (32767 - f) * 2)
                                             : (f < 16384 ? 32767 : (32767 - f) * 2);
        return mul15(cosq(c), win) * 3 >> 1;
    }
    }
    return cosq((uint32_t)w << 17);
}

/* ============================================================================================== the space */
#define RV_C 4u
#define RV_A 4u
static const uint16_t rv_comb_len[RV_C] = {3203, 3407, 2957, 3613};
static const uint16_t rv_ap_len[RV_A] = {556, 441, 579, 337};
static int16_t rv_comb[RV_C][4096] POOL;
static int16_t rv_ap[RV_A][1024] POOL;
static uint32_t rv_w;
static int32_t rv_lp[RV_C];
static int16_t echo_buf[ECHO_N] POOL;
static uint32_t echo_w;
static int32_t echo_lp;

static inline int32_t allpass(uint32_t i, int32_t x)
{
    uint32_t L = rv_ap_len[i];
    int32_t d = rv_ap[i][(rv_w - L) & 1023u];
    int32_t v = x + (d >> 1);
    rv_ap[i][rv_w & 1023u] = (int16_t)clampi(v, -32767, 32767);
    return d - (v >> 1);
}

/* ============================================================================================ the sky, a block */
static uint32_t sky_last_clk = ~0u, sky_ran;
static int8_t pair_side[16];                    /* which planet of a pair is ahead (+1, -1; 0: not known yet) */

static void sides_forget(void) { for (uint32_t k = 0; k < 16u; k++) pair_side[k] = 0; }

static void sky_to_start(void)
{
    uint32_t np = nplanets > NP ? NP : nplanets;
    for (uint32_t i = 0; i < NP; i++) { pl[i].ph = p_start[i]; pl[i].travel = QUARTER_TURN; }
    sides_forget();
    /* the planets that start in front of you ring at once; two or more together: a conjunction */
    uint32_t front = 0, mask = 0;
    for (uint32_t i = 0; i < np; i++) {
        int32_t d = (int32_t)pl[i].ph;
        if ((d < 0 ? -(d + 1) : d) < (int32_t)(QUARTER_TURN >> 5)) { if (sky_on) strike(i, front ? Q15 : 28000); front++; mask |= 1u << i; }
    }
    if (front >= 2u && sky_on) {
        glow = Q15;
        conj_count++;
        if (front >= 3u) grand_count++;
        uint32_t m = 0;
        for (uint32_t i = 0; i < np; i++) for (uint32_t j = i + 1u; j < np; j++) if ((mask >> i & 1u) && (mask >> j & 1u)) m |= pair_bit(i, j);
        conj_mask_pub = m;
    }
}

static void sky_block(uint32_t n, int32_t lfo_orbits)
{
    if (sky_reset) { sky_reset = 0; sky_to_start(); }
    uint32_t np = nplanets > NP ? NP : nplanets;
    uint32_t hit = p_hit;
    if (hit) { p_hit = 0; for (uint32_t i = 0; i < NP; i++) if (hit >> i & 1u) strike(i, 28000); }
    /* the clock: when PLAY starts, every planet goes back to its START, then keeps to PLAY's beats */
    uint8_t tick = 0;
    if (clk_run) {
        if (!sky_ran) { sky_ran = 1; sky_to_start(); sky_last_clk = ~0u; }
        if (clk_tick != sky_last_clk) { sky_last_clk = clk_tick; tick = 1; }
    } else sky_ran = 0;
    if (!sky_on) return;
    uint32_t bi = (uint32_t)clampi((int32_t)beat_inc + mul15((int32_t)beat_inc, lfo_orbits), 0, 0x7FFFFFFF);
    for (uint32_t i = 0; i < np; i++) {
        int32_t step = (int32_t)(((uint64_t)bi * n * p_rate[i]) >> 24);
        if (tick && !lfo_orbits) {              /* (PLAY: where it should be by now, a little nearer each tick) */
            uint32_t want = p_start[i] + clk_tick * p_tick_rate[i];
            step += (int32_t)(want - pl[i].ph) >> 3;
            if (step < 0) step = 0;             /* (it waits; it never goes back) */
        }
        uint32_t old = pl[i].ph;
        pl[i].ph += (uint32_t)step;
        pl[i].travel += (uint32_t)step;
        if (pl[i].travel > 0x80000000u) pl[i].travel = 0x80000000u;
        if (pl[i].ph < old && pl[i].travel >= QUARTER_TURN) strike(i, 24000);   /* (in front of you: it rings) */
    }
    /* conjunctions: one planet has just overtaken another (the one ahead is now the other one) */
    uint32_t fresh = 0, who = 0, mask = 0;
    for (uint32_t i = 0; i < np; i++)
        for (uint32_t j = i + 1u; j < np; j++) {
            uint32_t bit = pair_bit(i, j), k = 0;
            while (!(bit >> k & 1u)) k++;
            int32_t d = (int32_t)(pl[i].ph - pl[j].ph);
            if (!d) continue;
            int8_t side = d > 0 ? 1 : -1;
            uint32_t ad = d < 0 ? (uint32_t)-(d + 1) : (uint32_t)d;
            if (ad >= QUARTER_TURN) { pair_side[k] = 0; continue; }   /* (far apart: not this way round) */
            if (pair_side[k] && pair_side[k] != side) { fresh++; who |= 1u << i | 1u << j; mask |= bit; }
            pair_side[k] = side;
        }
    if (fresh) {
        uint32_t many = 0;
        for (uint32_t i = 0; i < np; i++) if (who >> i & 1u) many++;
        conj_count++;
        conj_mask_pub = mask;
        if (many >= 3u) grand_count++;
        if (lineup_q15) {
            int32_t acc = 16000 + mul15(lineup_q15, Q15 - 16000);
            for (uint32_t i = 0; i < np; i++) if (who >> i & 1u) strike(i, acc);
            int32_t g = glow + mul15(mul15(sun_glow_amt, lineup_q15), many >= 3u ? Q15 : 20000);
            glow = g > Q15 ? Q15 : g;
        }
    }
}

/* ================================================================================================ the block */
#define MIX_Q15 12500                           /* the voices' sum into the FX (0.38: five planets and a conjunction fit) */
#define LIM_T 12500                             /* the limiter's threshold, after LEVEL */
#define KNEE 13500                              /* clean below; above it a soft shoulder up to 16000 */
static int32_t out_dc[2], lim_env, lim_g = Q15;

static void tellurion_block(int32_t *out, uint32_t frames)
{
    /* ---- the events from the main loop */
    while (nq_r != nq_w) {
        nev_t e = nq[nq_r % NQ];
        nq_r++;
        switch (e.type) {
        case EV_ON: comet_note_on(e.note, e.pitch); break;
        case EV_OFF: comet_note_off(e.note); break;
        default: comet_all_off(); break;
        }
    }

    for (uint32_t b = 0; b < frames; b += SUB) {
        uint32_t n = frames - b < SUB ? frames - b : SUB;
        seq_arp_block(n);

        /* ---- the LFO */
        lfo_ph += lfo_inc * n;
        lfo_ph_pub = lfo_ph;
        int32_t lfo = lfo_on_now ? mul15(lfo_value(lfo_ph), lfo_depth_q15) : 0;
        int32_t vib = 0, tim = 0, lorb = 0, lsun = 0;
        switch (lfo_target) {
        case LT_VIBRATO: vib = (lfo * 64) >> 15; break;           /* (a quarter of a semitone either way) */
        case LT_TIMBRE: tim = lfo >> 1; break;
        case LT_ORBITS: lorb = lfo >> 1; break;                    /* (the sky faster and slower: up to +-50 %) */
        default: lsun = lfo; break;
        }

        sky_block(n, lorb);
        uint32_t np = nplanets > NP ? NP : nplanets;

        /* ---- the planets: their rings, their bends, where they sound */
        vblock_t vb[NV];
        uint8_t live[NV];
        for (uint32_t i = 0; i < NP; i++) {
            if (pl[i].rising) {
                pl[i].env += atk_step;
                if (pl[i].env >= pl[i].peak) { pl[i].env = pl[i].peak; pl[i].rising = 0; }
            } else pl[i].env = (int32_t)(((int64_t)pl[i].env * (p_fall[i] >> 9)) >> 15);
            if (i >= np) { pl[i].env = mul15(pl[i].env, 30000); pl[i].rising = 0; }   /* (gone from the sky: it fades) */
            pl[i].bend = (int32_t)(((int64_t)pl[i].bend * (dcw_fall >> 8)) >> 16);
            p_env_pub[i] = pl[i].env;
            p_ph_pub[i] = pl[i].ph;
            voice_t *v = &vo[i];
            v->pitch = p_pitch[i] + vib;
            int32_t acc = pl[i].peak > 28000 ? 7000 : 0;           /* (a conjunction rings brighter) */
            int32_t d = mul15(dcw_q15 + acc, pl[i].bend >> 9) + tim;
            pd_setup(&vb[i], v, p_wave[i], d, mul15(pl[i].env, p_level[i]));
            int32_t x = sinq(pl[i].ph);                            /* (left and right as it goes round) */
            vb[i].gl = 23170 - mul15(x, 13000);
            vb[i].gr = 23170 + mul15(x, 13000);
        }

        /* ---- the comet */
        if (cm.gate) { cm.env += atk_step; if (cm.env > Q15) cm.env = Q15; }
        else cm.env = (int32_t)(((int64_t)cm.env * (comet_rel_fall >> 9)) >> 15);
        cm.bend = (int32_t)(((int64_t)cm.bend * (dcw_fall >> 8)) >> 16);
        if (cm.gate && cm.bend < (1 << 22)) cm.bend = 1 << 22;    /* (while it is held, some bend stays) */
        voice_t *vc = &vo[V_COMET];
        vc->pitch += mul15(cm.target - vc->pitch, comet_glide);
        if (cm.target - vc->pitch < 2 && vc->pitch - cm.target < 2) vc->pitch = cm.target;
        int32_t cpitch = vc->pitch;
        vc->pitch = cpitch + vib;
        pd_setup(&vb[V_COMET], vc, comet_wave, mul15(comet_bright, cm.bend >> 9) + tim, mul15(cm.env, comet_lvl));
        vb[V_COMET].inc2 = pitch_inc(vc->pitch + comet_tail);
        vb[V_COMET].tail = comet_tail ? 14000 : 0;
        vc->pitch = cpitch;
        comet_pub = cm.env > 300 ? cm.target : -1;

        /* ---- the sun */
        glow = (int32_t)(((int64_t)glow * (sun_swell_fall >> 9)) >> 15);
        glow_pub = glow;
        voice_t *vs = &vo[V_SUN];
        vs->pitch = sun_pitch;
        int32_t slvl = mul15(sun_lvl, Q15 - 8000 + mul15(glow, 20000) + (lsun >> 2));
        if (sky_on && sun_wake < Q15) sun_wake += 48;   /* (a quarter of a second) */
        slvl = mul15(slvl, sun_wake);
        sun_bend += (clampi(sun_bright + mul15(glow, Q15 - sun_bright) + (lsun >> 1), 0, Q15) - sun_bend) >> 3;
        pd_setup(&vb[V_SUN], vs, sun_wave, sun_bend, clampi(slvl, 0, Q15));

        for (uint32_t i = 0; i < NV; i++) live[i] = vb[i].amp0 != 0 || vo[i].amp != 0;

        int32_t rsize = rev_size_q15, rmix = rev_mix_q15;
        int32_t rfb = 22938 + (int32_t)(((int64_t)rsize * 8520) >> 15);
        int32_t rdamp = 9000 + (int32_t)(((int64_t)(Q15 - rsize) * 12000) >> 15);
        uint32_t rlen[RV_C];
        for (uint32_t c = 0; c < RV_C; c++) rlen[c] = 900u + (uint32_t)(((uint64_t)(rv_comb_len[c] - 900u) * (uint32_t)rsize) >> 15);
        uint32_t elen = (uint32_t)clampi(echo_len, 64, (int32_t)ECHO_N - 4);
        int32_t efb = echo_fb_q15, emix = echo_mix_q15, lvl = level_q15;

        for (uint32_t s = 0; s < n; s++) {
            int32_t sl = 0, sr = 0;
            for (uint32_t i = 0; i < NV; i++) {
                if (!live[i]) continue;
                vblock_t *q = &vb[i];
                voice_t *v = &vo[i];
                int32_t a = q->amp0 + q->amp_step * (int32_t)s;
                v->ph += q->inc;
                int32_t y = mul15(pd_wave(q, v->ph), a);
                if (q->tail) {                  /* (the comet's tail: a second wave a little apart, to the right) */
                    v->ph2 += q->inc2;
                    int32_t t = mul15(mul15(pd_wave(q, v->ph2), a), q->tail);
                    sl += mul15(y, q->gl);
                    sr += mul15(y, 12000) + t;
                    continue;
                }
                sl += mul15(y, q->gl);
                sr += mul15(y, q->gr);
            }
            int32_t dl = mul15(sl, MIX_Q15), dr = mul15(sr, MIX_Q15);   /* (the voices into the space: room to ring) */
            int32_t dry = (dl + dr) >> 1;
            /* the reverb */
            int32_t rin = dry >> 2, racc = 0;
            for (uint32_t c = 0; c < RV_C; c++) {
                int32_t d = rv_comb[c][(rv_w - rlen[c]) & 4095u];
                rv_lp[c] += (int32_t)(((int64_t)(d - rv_lp[c]) * (Q15 - rdamp)) >> 15);
                rv_comb[c][rv_w & 4095u] = (int16_t)clampi(rin + mul15(rv_lp[c], rfb), -32767, 32767);
                racc += d;
            }
            racc >>= 1;
            int32_t rl = allpass(1, allpass(0, racc)), rr = allpass(3, allpass(2, racc));
            rv_w++;
            /* the echo */
            int32_t e = echo_buf[(echo_w - elen) & (ECHO_N - 1u)] * 2;
            echo_lp += (e - echo_lp) >> 2;
            e = echo_lp;
            echo_buf[echo_w & (ECHO_N - 1u)] = (int16_t)(softq(dry + mul15(e, efb)) >> 1);
            echo_w++;
            int32_t o[2];
            int32_t wet_e = mul15(e, emix);
            o[0] = dl + mul15(rl, rmix) * 2 + wet_e;
            o[1] = dr + mul15(rr, rmix) * 2 + wet_e;
            int32_t pk = 0;
            for (uint32_t c = 0; c < 2u; c++) {
                o[c] = mul15(o[c], lvl);
                out_dc[c] += o[c] - (out_dc[c] >> 9);
                o[c] -= out_dc[c] >> 9;
                int32_t a = o[c] < 0 ? -o[c] : o[c];
                if (a > pk) pk = a;
            }
            /* the limiter: the peak at once, the gain down in a third of a millisecond and back up slowly, so it
             * never bends a wave; then clean up to KNEE and a soft shoulder to the ceiling (16000) for what slips by */
            if (pk > lim_env) lim_env = pk; else lim_env -= lim_env >> 13;
            int32_t gt = lim_env > LIM_T ? (int32_t)((uint32_t)LIM_T * 32768u / (uint32_t)lim_env) : Q15;
            lim_g += gt < lim_g ? (gt - lim_g) >> 4 : (gt - lim_g) >> 11;
            for (uint32_t c = 0; c < 2u; c++) {
                int32_t v = mul15(o[c], lim_g), a = v < 0 ? -v : v;
                if (a > KNEE) {
                    int32_t e = clampi(a - KNEE, 0, 16383);
                    a = KNEE + mul15(softq(e << 3), 16000 - KNEE);
                    v = v < 0 ? -a : a;
                }
                out[2u * (b + s) + c] += v;
            }
        }
        /* ---- once in a while: the levels */
        static uint32_t win;
        win += n;
        if (win >= 2048u) {
            win = 0;
            out_lev_pub = lim_env;
            lim_pub = lim_g;
        }
    }
}
