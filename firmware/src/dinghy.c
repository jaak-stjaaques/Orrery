/* SPDX-License-Identifier: GPL-3.0-only */
/* TELLURION: an FM-1 firmware on Dinghy. A clockwork solar system that plays itself: up to five planets go round a sun,
 * each one rings a note when it passes in front of you. How long a planet takes to go round is its rhythm, how far
 * it is from the sun its note; when one planet overtakes another, both ring together (a conjunction). The keys play
 * a comet of your own across the sky. The sound is phase distortion, as on Casio's CZ synths. The scale comes last.
 *
 *   HOME  SYSTEM (a set of orbits and distances for the five planets), PLANETS (how many are in the sky), SPEED (the
 *         sky against the tempo), LINE UP (how hard conjunctions ring)
 *   EDIT  seven pages (EDIT again, or SELECT): PLANET 1 .. 5 (ORBIT, DISTANCE, MASS, START), SUN (LEVEL, GLOW,
 *         BRIGHT, SWELL), COMET (LEVEL, GLIDE, TAIL, BRIGHT). ALGORITHM: the WAVE of the page's planet, sun or comet.
 *         On a PLANET page the keys tune that planet (and ring it)
 *   ENV   the planets: ATTACK, RING, DCW (how bright a strike is), DCW FALL (how fast it gets mellow again)
 *   FX    SPACE, REVERB, ECHO TIME, ECHO
 *   LFO   TARGET, RATE, DEPTH, SHAPE. LFO again: on / off
 *   ARP   the comet: PATTERN, RATE, RANGE, GATE. ARP again: on / off, hold: LATCH
 *   SEQ   32 steps of comet notes, and MOTION (4 lanes of recorded knob moves). RATE, GATE, LENGTH, MOTION
 *   GLO   KEY, SCALE, SCALE ON / OFF, PURE (GLO again: TEMPO, CONCERT, MIDI CH, SYNC)
 *   SEL   the clockwork: the sky turns, or stands still. Hold it: every planet back to its START
 *   PLAY  the transport: the sky starts from its START and keeps to PLAY's beats (and the SEQ plays)
 *   SELECT the EDIT page.  ALGORITHM the WAVE on it.  PRESETS the sounds.  SAVE into a USER slot
 *
 * The files: tellurion.h (the sky, the planets, the sun, the comet, phase distortion, the space, the limiter; the audio
 * interrupt), scale.h (the scales), this file (the systems, the keys, the sounds, the motion lanes, the pages).
 * platform.c and the kit_*.h are Dinghy's. */
#include <stdint.h>
#define APP_NAME "TELLURION"
static void app_idle(void);
static void clock_rt(uint32_t st);
#define LCD_IDLE app_idle                       /* while the screen's DMA runs: MIDI in */
#define MIDI_RT_HOOK(st) clock_rt(st)           /* clock and transport as they arrive: kit_clock.h */
#define LCD_MIRROR 1                            /* FM-1 Mirror: kit_mirror.h */
#define CV_MAX (240u * 150u)
#define BACKUP_TAG0 'O'
#define BACKUP_TAG1 'R'
#include "platform.c"
#if BOARD_SMK37
#include "smk_wheel.h"
#endif

#include "kit_clock.h"
#include "tellurion.h"
#include "scale.h"

static void live_note(uint32_t on, uint32_t note, uint32_t vel);
static void live_panic(void);
static void midi_program(uint32_t p);
static void midi_cc(uint32_t n, uint32_t v);
#define MIDI_NOTE(on, note, vel) live_note(on, note, vel)
#define MIDI_PANIC() live_panic()
#define MIDI_PROGRAM(p) midi_program(p)
#define MIDI_CC(n, v) midi_cc(n, v)
#include "kit_midi.h"

static void app_audio(int32_t *out, uint32_t frames)
{
    clock_audio(frames);
    tellurion_block(out, frames);
    int32_t vol = midi_vol_q15();
    for (uint32_t i = 0; i < 2u * frames; i++) out[i] = (out[i] * (vol >> 2)) >> 13;
}

#include "kit_mirror.h"
#define BACKUP_STOP() (live_panic(), clock_stop())
#include "kit_backup.h"

/* ---------------------------------------------------------------------------------------------- settings
 * How you play, not the sound: the key, the scale, the tempo... SAVE keeps them with the MIDI settings. */
#define LONG_MS 700u
#define SET_VER 1u
#define SCALE_DEFAULT 3u                        /* MAJOR PENT: no note of it clashes with another */
static struct {
    uint8_t ver, ch, sync_int, tempo, key, scale, snap, pure;
    int8_t octave, concert;                     /* OCT- / OCT+ (the keys); CONCERT: the whole instrument, in cents */
    uint8_t pad[2];
} set = {SET_VER, 0, 0, 100, 0, SCALE_DEFAULT, 1, 1, 0, 0, {0, 0}};

static char *put_num(char *p, int32_t v, int sign)
{
    char tmp[12];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0) *p++ = '-';
    else if (sign && v > 0) *p++ = '+';
    do { tmp[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    while (n) *p++ = tmp[--n];
    *p = 0;
    return p;
}

static char *put_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    *p = 0;
    return p;
}

static const char *const pc_names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

/* ---------------------------------------------------------------------------------------------- the systems
 * A SYSTEM is a sky to start from: each planet's ORBIT, DISTANCE and START. ORBIT is how many beats a planet takes
 * to go round (as a list: from half a beat to 32 beats, and KEPLER, where the distance sets it, as in the real sky:
 * a planet four times as far takes eight times as long). DISTANCE is one of 16 rings round the sun: near is high,
 * far is low (on the scale). START is where it stands when the sky starts: 0, in front of you. */
#define ORBITS 21u
#define KEPLER (ORBITS - 1u)
static const uint16_t orbit_q8[ORBITS - 1u] = {128, 192, 256, 384, 512, 640, 768, 1024, 1280, 1536, 1792, 2048, 2304,
                                               2560, 2816, 3072, 3328, 4096, 6144, 8192};
#define RINGS 16u
#define STARTS 16u
typedef struct { const char *name; uint8_t orbit[NP], dist[NP], start[NP]; } system_t;
#define SYSTEMS 9u
static const system_t systems[SYSTEMS] = {
    /* name             orbits (list index)    distances            starts */
    {"CLOCKWORK", {2, 4, 6, 7, 9}, {3, 6, 8, 10, 13}, {0, 0, 0, 0, 0}},          /* 1 2 3 4 6 beats */
    {"LAPLACE", {2, 4, 7, 11, 17}, {2, 5, 8, 11, 14}, {0, 0, 0, 0, 0}},          /* 1 2 4 8 16: Jupiter's moons */
    {"FIBONACCI", {4, 6, 8, 11, 16}, {3, 5, 7, 10, 14}, {0, 0, 0, 0, 0}},        /* 2 3 5 8 13 */
    {"PRIMES", {4, 6, 8, 10, 14}, {4, 6, 8, 11, 13}, {0, 0, 0, 0, 0}},           /* 2 3 5 7 11 */
    {"3 AGAINST 4", {6, 7, 9, 11, 15}, {2, 4, 7, 9, 12}, {0, 0, 0, 0, 0}},       /* 3 4 6 8 12 */
    {"OFFBEAT MOONS", {0, 1, 3, 6, 9}, {1, 3, 5, 8, 12}, {0, 8, 4, 0, 8}},       /* 1/2 3/4 1.5 3 6 */
    {"SOLAR", {2, 5, 7, 10, 19}, {2, 4, 5, 7, 14}, {0, 3, 6, 9, 12}},            /* 1 2.5 4 7 32: Mercury .. Jupiter */
    {"KEPLER", {KEPLER, KEPLER, KEPLER, KEPLER, KEPLER}, {2, 4, 6, 9, 13}, {0, 0, 0, 0, 0}},
    {"GREAT YEAR", {15, 16, 17, 18, 19}, {1, 4, 7, 10, 13}, {0, 4, 8, 12, 2}},   /* 12 13 16 24 32: slow */
};
/* SPEED: the sky against the tempo */
#define SPEEDS 9u
static const uint8_t speed_num[SPEEDS] = {1, 1, 1, 2, 1, 3, 2, 3, 4}, speed_den[SPEEDS] = {4, 3, 2, 3, 1, 2, 1, 1, 1};
static const char *const speed_names[SPEEDS] = {"1/4 TEMPO", "1/3 TEMPO", "1/2 TEMPO", "2/3 TEMPO", "THE TEMPO",
                                                "1.5 X", "2 X", "3 X", "4 X"};

/* PURE: each degree of the key as a pure interval against the sun (5-limit; the minor 7th 9:5), in cents */
static const int8_t pure_cents[12] = {0, 12, 4, 16, -14, -2, -10, 2, 14, -16, 18, -12};

static void scale_apply(void)
{
    scale_select(set.scale);
    scale_now.transpose = (int8_t)set.key;
}

/* a pitch -> PURE (on a note the scale does not tune itself: the interval against the sun) and CONCERT */
static int32_t finish_pitch(int32_t p)
{
    int32_t pc = (((p + 128) >> 8) - (SCALE_BASE + set.key) + 1200) % 12;
    if (set.pure && (!set.snap || !scales[scale_now.scale].cents[pc])) p += pure_cents[pc] * 256 / 100;
    return p + set.concert * 256 / 100;
}
/* a played note -> the pitch that sounds: SCALE ON, the nearest note of the scale; SCALE OFF, the key as it is */
static int32_t snap_pitch(int32_t note)
{
    if (!set.snap) return finish_pitch(note * 256);
    return finish_pitch(scale_step_pitch(scale_note_step(note)));
}
static int8_t xpose;                            /* GLO: the keys moved the key by this (the SEQ and the ARP follow) */
static int32_t seq_pitch_of(uint8_t note) { return snap_pitch(note + xpose); }
/* a ring round the sun (1 near .. 16 far) -> its note: the farthest is the key's note in octave 3, each ring nearer
 * the next note of the scale up (SCALE OFF: two semitones up) */
static int32_t ring_pitch(uint32_t d)
{
    if (d < 1u) d = 1u;
    if (d > RINGS) d = RINGS;
    if (!set.snap) return finish_pitch((SCALE_BASE + (int32_t)set.key + 2 * (int32_t)(RINGS - d)) * 256);
    return finish_pitch(scale_step_pitch((int32_t)(RINGS - d)));
}
static int32_t sun_pitch_now(void) { return finish_pitch((SCALE_BASE - 12 + (int32_t)set.key) * 256); }
static int32_t lowest_note(void) { return 53 + 12 * set.octave; }   /* F3 (the lowest key), by OCT- / OCT+ */

/* ---------------------------------------------------------------------------------------------- the sound
 * Every setting of a sound is one byte in pat.v[]: the pages, SAVE, the motion lanes all work on it by number. */
enum {
    PR_SYSTEM = 0, PR_PLANETS, PR_SPEED, PR_LINEUP,
    PR_ORBIT, PR_DIST = PR_ORBIT + NP, PR_MASS = PR_DIST + NP, PR_START = PR_MASS + NP, PR_WAVE = PR_START + NP,
    PR_SUN_LVL = PR_WAVE + NP, PR_GLOW, PR_SUN_BRIGHT, PR_SWELL, PR_SUN_WAVE,
    PR_COMET_LVL, PR_GLIDE, PR_TAIL, PR_COMET_BRIGHT, PR_COMET_WAVE,
    PR_ATK, PR_RING, PR_DCW, PR_DCW_FALL,
    PR_SPACE, PR_REVERB, PR_ECHO_TIME, PR_ECHO,
    PR_LFO_TGT, PR_LFO_RATE, PR_LFO_DEPTH, PR_LFO_SHAPE, PR_LFO_ON,
    PR_ARP_PAT, PR_ARP_RATE, PR_ARP_OCT, PR_ARP_GATE, PR_ARP_ON, PR_ARP_LATCH,
    NPARAM
};
static const char *const echo_time_names[] = {"1/16", "1/8", "1/8 D", "1/4", "1/4 D", "1/2"};
static const uint16_t echo_quarters_q8[] = {64, 128, 192, 256, 384, 512};
#define ECHO_TIMES 6u
typedef struct { uint8_t lo, hi, step; } pdef_t;
static pdef_t pdef[NPARAM];
static void pdef_set(uint32_t id, uint32_t n, uint8_t lo, uint8_t hi, uint8_t step)
{
    for (uint32_t k = 0; k < n; k++) { pdef[id + k].lo = lo; pdef[id + k].hi = hi; pdef[id + k].step = step; }
}
static void pdef_init(void)
{
    pdef_set(0, NPARAM, 0, 100, 2);             /* (a percentage, unless said otherwise) */
    pdef_set(PR_SYSTEM, 1, 0, SYSTEMS - 1, 1);
    pdef_set(PR_PLANETS, 1, 1, NP, 1);
    pdef_set(PR_SPEED, 1, 0, SPEEDS - 1, 1);
    pdef_set(PR_ORBIT, NP, 0, ORBITS - 1, 1);
    pdef_set(PR_DIST, NP, 1, RINGS, 1);
    pdef_set(PR_START, NP, 0, STARTS - 1, 1);
    pdef_set(PR_WAVE, NP, 0, WAVES - 1, 1);
    pdef_set(PR_SUN_WAVE, 1, 0, WAVES - 1, 1);
    pdef_set(PR_COMET_WAVE, 1, 0, WAVES - 1, 1);
    pdef_set(PR_ECHO_TIME, 1, 0, ECHO_TIMES - 1, 1);
    pdef_set(PR_LFO_TGT, 1, 0, LFO_TARGETS - 1, 1);
    pdef_set(PR_LFO_SHAPE, 1, 0, LFO_SHAPES - 1, 1);
    pdef_set(PR_LFO_ON, 1, 0, 1, 1);
    pdef_set(PR_ARP_PAT, 1, 0, ARP_PATTERNS - 1, 1);
    pdef_set(PR_ARP_RATE, 1, 0, ARP_RATES - 1, 1);
    pdef_set(PR_ARP_OCT, 1, 1, 3, 1);
    pdef_set(PR_ARP_GATE, 1, 5, 100, 5);
    pdef_set(PR_ARP_ON, 2, 0, 1, 1);
}
static uint8_t param_discrete(uint8_t id) { return pdef[id].hi - pdef[id].lo < 25u; }

typedef struct { uint8_t v[NPARAM]; uint8_t pad[64 - NPARAM]; } patch_t;
static patch_t pat;

#define FACTORY 8u
#define USERS 8u
static const char *const factory_names[FACTORY] = {
    "FIRST LIGHT", "LAPLACE", "FIBONACCI SKY", "PRIME NUMBERS", "KEPLER'S DREAM", "GREAT YEAR", "OFFBEAT MOONS",
    "COMET NIGHT"
};
/* a factory sound: the defaults, its SYSTEM's planets, then these settings changed (number, value; 0xFF ends it) */
static const uint8_t factory_diff[FACTORY][48] = {
    {0xFF},
    {PR_SYSTEM, 1, PR_PLANETS, 4, PR_LINEUP, 70, PR_WAVE, W_RESO_SAW, PR_WAVE + 1, W_RESO_TRI, PR_WAVE + 2, W_SAW,
     PR_WAVE + 3, W_RESO_TRAP, PR_DCW, 64, PR_RING, 40, PR_ECHO, 24, PR_ECHO_TIME, 2, 0xFF},
    {PR_SYSTEM, 2, PR_PLANETS, 5, PR_SPEED, 6, PR_WAVE, W_DOUBLE, PR_WAVE + 1, W_DOUBLE, PR_WAVE + 2, W_DOUBLE,
     PR_WAVE + 3, W_DOUBLE, PR_WAVE + 4, W_DOUBLE, PR_DCW, 70, PR_DCW_FALL, 60, PR_RING, 36, PR_SPACE, 60, 0xFF},
    {PR_SYSTEM, 3, PR_PLANETS, 5, PR_SPEED, 6, PR_WAVE, W_SQUARE, PR_WAVE + 1, W_PULSE, PR_WAVE + 2, W_SQUARE,
     PR_WAVE + 3, W_PULSE, PR_WAVE + 4, W_SQUARE, PR_DCW, 76, PR_DCW_FALL, 76, PR_RING, 20, PR_LINEUP, 80,
     PR_ECHO, 20, PR_ECHO_TIME, 1, 0xFF},
    {PR_SYSTEM, 7, PR_PLANETS, 5, PR_RING, 80, PR_DCW, 30, PR_DCW_FALL, 30, PR_SPACE, 90, PR_REVERB, 50,
     PR_SUN_LVL, 56, PR_SWELL, 80, PR_ATK, 30, PR_LFO_ON, 1, PR_LFO_TGT, LT_ORBITS, PR_LFO_RATE, 10, PR_LFO_DEPTH, 30, 0xFF},
    {PR_SYSTEM, 8, PR_PLANETS, 5, PR_SPEED, 8, PR_RING, 70, PR_SUN_LVL, 60, PR_GLOW, 90, PR_SWELL, 90,
     PR_SUN_WAVE, W_RESO_TRI, PR_LINEUP, 90, PR_SPACE, 80, PR_REVERB, 44, 0xFF},
    {PR_SYSTEM, 5, PR_PLANETS, 5, PR_WAVE, W_PULSE, PR_WAVE + 1, W_SAWPULSE, PR_WAVE + 2, W_RESO_TRAP,
     PR_WAVE + 3, W_SAW, PR_WAVE + 4, W_PULSE, PR_RING, 24, PR_DCW, 80, PR_DCW_FALL, 70, PR_ECHO, 30, PR_ECHO_TIME, 2,
     PR_SUN_LVL, 20, 0xFF},
    {PR_SYSTEM, 6, PR_PLANETS, 3, PR_COMET_LVL, 86, PR_GLIDE, 40, PR_TAIL, 50, PR_COMET_BRIGHT, 70,
     PR_COMET_WAVE, W_RESO_SAW, PR_LFO_ON, 1, PR_LFO_TGT, LT_VIBRATO, PR_LFO_RATE, 46, PR_LFO_DEPTH, 16, PR_ECHO, 30,
     PR_ECHO_TIME, 4, PR_RING, 46, 0xFF},
};

static struct { uint32_t magic; patch_t user[USERS]; } store;
#define PRESET_MAGIC 0x3159524Fu                /* "ORY1" */
#define PRESET_BLOB 0u
static uint8_t preset, last_user = FACTORY;

static void preset_name(uint8_t p, char *b)
{
    if (p < FACTORY) { put_str(b, factory_names[p]); return; }
    put_str(b, "USER ");
    b[5] = (char)('1' + p - FACTORY);
    b[6] = 0;
}

static int patch_ok(const patch_t *s)           /* a sound read from flash, checked value by value */
{
    for (uint32_t i = 0; i < NPARAM; i++) if (s->v[i] < pdef[i].lo || s->v[i] > pdef[i].hi) return 0;
    return 1;
}

static void system_into(patch_t *p, uint8_t s)  /* a SYSTEM's planets into a sound */
{
    const system_t *sy = &systems[s % SYSTEMS];
    p->v[PR_SYSTEM] = (uint8_t)(s % SYSTEMS);
    for (uint32_t i = 0; i < NP; i++) {
        p->v[PR_ORBIT + i] = sy->orbit[i];
        p->v[PR_DIST + i] = sy->dist[i];
        p->v[PR_START + i] = sy->start[i];
    }
}
static int system_kept(void)                    /* the planets are still the SYSTEM's own */
{
    const system_t *sy = &systems[pat.v[PR_SYSTEM] % SYSTEMS];
    for (uint32_t i = 0; i < NP; i++)
        if (pat.v[PR_ORBIT + i] != sy->orbit[i] || pat.v[PR_DIST + i] != sy->dist[i] || pat.v[PR_START + i] != sy->start[i]) return 0;
    return 1;
}

static void defaults_into(patch_t *p)
{
    static const uint8_t wave0[NP] = {W_RESO_TRI, W_SAW, W_DOUBLE, W_RESO_TRAP, W_SQUARE};
    for (uint32_t k = 0; k < sizeof p->pad; k++) p->pad[k] = 0;
    for (uint32_t k = 0; k < NPARAM; k++) p->v[k] = 0;
    system_into(p, 0);
    p->v[PR_PLANETS] = 3;
    p->v[PR_SPEED] = 4;
    p->v[PR_LINEUP] = 50;
    for (uint32_t i = 0; i < NP; i++) { p->v[PR_MASS + i] = 50; p->v[PR_WAVE + i] = wave0[i]; }
    p->v[PR_SUN_LVL] = 40; p->v[PR_GLOW] = 60; p->v[PR_SUN_BRIGHT] = 20; p->v[PR_SWELL] = 50; p->v[PR_SUN_WAVE] = W_SAW;
    p->v[PR_COMET_LVL] = 70; p->v[PR_GLIDE] = 10; p->v[PR_TAIL] = 20; p->v[PR_COMET_BRIGHT] = 50; p->v[PR_COMET_WAVE] = W_SAWPULSE;
    p->v[PR_ATK] = 4; p->v[PR_RING] = 50; p->v[PR_DCW] = 50; p->v[PR_DCW_FALL] = 50;
    p->v[PR_SPACE] = 50; p->v[PR_REVERB] = 30; p->v[PR_ECHO_TIME] = 2; p->v[PR_ECHO] = 16;
    p->v[PR_LFO_TGT] = LT_VIBRATO; p->v[PR_LFO_RATE] = 50; p->v[PR_LFO_DEPTH] = 12; p->v[PR_LFO_SHAPE] = LS_SINE;
    p->v[PR_ARP_PAT] = AP_UP; p->v[PR_ARP_RATE] = 4; p->v[PR_ARP_OCT] = 1; p->v[PR_ARP_GATE] = 60;
}

static void factory_patch(uint8_t i, patch_t *p)
{
    defaults_into(p);
    const uint8_t *d = factory_diff[i % FACTORY];
    for (uint32_t k = 0; k + 1u < sizeof factory_diff[0] && d[k] != 0xFF; k += 2)
        if (d[k] == PR_SYSTEM) system_into(p, d[k + 1]);
    for (uint32_t k = 0; k + 1u < sizeof factory_diff[0] && d[k] != 0xFF; k += 2)
        if (d[k] < NPARAM && d[k] != PR_SYSTEM) p->v[d[k]] = d[k + 1];
}

static void preset_load(uint8_t p)
{
    if (p >= FACTORY + USERS) p = 0;
    preset = p;
    patch_t next;
    if (p < FACTORY) factory_patch(p, &next);
    else { next = store.user[p - FACTORY]; if (!patch_ok(&next)) factory_patch(p % FACTORY, &next); }
    pat = next;
    if (p >= FACTORY) last_user = p;
    sky_reset = 1;                              /* (a new sky: from its START) */
}

static void presets_init(void)
{
    if (blob_load(PRESET_BLOB, &store, sizeof store) < 0 || store.magic != PRESET_MAGIC) {
        store.magic = PRESET_MAGIC;
        for (uint32_t i = 0; i < USERS; i++) factory_patch((uint8_t)i, &store.user[i]);
    }
    for (uint32_t i = 0; i < USERS; i++) if (!patch_ok(&store.user[i])) factory_patch((uint8_t)i, &store.user[i]);
}

static void midi_program(uint32_t p) { preset_load((uint8_t)(p % (FACTORY + USERS))); }

static void held_publish(void);
static void glo_key(uint8_t note)               /* a key on the GLO page: the new KEY; the SEQ and the ARP move with it */
{
    int32_t pc = note % 12, d = (pc - (int32_t)set.key + 18) % 12 - 6;
    set.key = (uint8_t)pc;
    xpose = (int8_t)(xpose + d);
    if (xpose > 12) xpose -= 12;
    if (xpose < -12) xpose += 12;
    scale_apply();
    held_publish();
}
static const char *say_glo_key(void)            /* "KEY E  SEQ ARP +4" */
{
    static char m[32];
    char *p = put_str(put_str(m, "KEY "), pc_names[set.key % 12u]);
    if (xpose) put_num(put_str(p, "  SEQ ARP "), xpose, 1);
    return m;
}

/* ------------------------------------------------------------------------------------- the derived settings */
static uint32_t blocks_of(uint32_t ms) { uint32_t b = ms * 2756u / 1000u; return b ? b : 1u; }
static uint32_t lfo_mhz(void)                   /* 0.02 .. 10 Hz, in thousandths */
{
    uint32_t e = pat.v[PR_LFO_RATE] * 9u * 768u / 100u, oct = e / 768u;
    return ((20u * (exp2_q30[e % 768u] >> 14)) >> 16) << oct;
}
static uint32_t bpm_now(void) { uint32_t b = (clock_bpm10() + 5u) / 10u; return b < 30u ? 30u : b > 300u ? 300u : b; }
static const uint8_t seq_div_ix[] = {2, 4, 6};  /* SEQ RATE: 1/8, 1/16, 1/32 (arp_div's) */
static const char *const seq_rate_names[] = {"1/8", "1/16", "1/32"};
enum { MO_OFF, MO_HALF, MO_ONE, MO_DOUBLE, MO_BACK, MOTION_SPEEDS };
static const char *const motion_names[MOTION_SPEEDS] = {"OFF", "HALF", "AS RECORDED", "DOUBLE", "BACKWARDS"};
static struct { uint8_t rate, gate, motion, pad; } seqset = {1, 60, MO_ONE, 0};
static uint32_t echo_samples(void)
{
    uint32_t s = 2646000u / bpm_now() * echo_quarters_q8[pat.v[PR_ECHO_TIME] % ECHO_TIMES] >> 8;
    return s > ECHO_N - 8u ? ECHO_N - 8u : s;
}
static uint32_t period_q8(uint32_t i)           /* a planet's orbit: beats a turn (Q8), SPEED not in it */
{
    uint8_t o = pat.v[PR_ORBIT + i];
    return o >= KEPLER ? kepler_q8[pat.v[PR_DIST + i] % (RINGS + 1u)] : orbit_q8[o];
}
static uint32_t ring_index(uint32_t i)          /* a planet's ring time (time_ms's index): RING, and MASS longer */
{
    uint32_t r = 26u + pat.v[PR_RING] * 54u / 100u + (i < NP ? pat.v[PR_MASS + i] * 20u / 100u : 10u);
    return r > 100u ? 100u : r;
}
static uint32_t dcw_fall_index(void) { return (100u - pat.v[PR_DCW_FALL]) * 85u / 100u; }
static uint32_t swell_index(void) { return 20u + pat.v[PR_SWELL] * 70u / 100u; }
static uint32_t glide_index(void) { return pat.v[PR_GLIDE] * 60u / 100u; }

static void sound_publish(void)
{
    uint32_t bpm = bpm_now(), sp = pat.v[PR_SPEED] % SPEEDS;
    nplanets = pat.v[PR_PLANETS];
    beat_inc = bpm * 16232u / 10u;              /* (2^32 / (44100 x 60) = 1623.2) */
    for (uint32_t i = 0; i < NP; i++) {
        uint32_t rate = (0x40000000u / period_q8(i)) * 4u * speed_num[sp] / speed_den[sp];   /* turns a beat, Q24 */
        p_rate[i] = rate;
        p_tick_rate[i] = rate / 3u * 32u + (rate % 3u) * 32u / 3u;   /* (Q24 a beat -> Q32 a tick: x 256 / 24) */
        p_start[i] = (uint32_t)pat.v[PR_START + i] << 28;
        p_pitch[i] = ring_pitch(pat.v[PR_DIST + i]);
        p_level[i] = 12000 + pat.v[PR_MASS + i] * 200;
        p_fall[i] = (int32_t)fall_q24[ring_index(i)];
        p_wave[i] = pat.v[PR_WAVE + i];
    }
    lineup_q15 = pat.v[PR_LINEUP] * 327;
    atk_step = (int32_t)(32767u / blocks_of(time_ms[pat.v[PR_ATK] * 70u / 100u]));
    if (!atk_step) atk_step = 1;
    dcw_q15 = pat.v[PR_DCW] * 327;
    dcw_fall = (int32_t)fall_q24[dcw_fall_index()];
    sun_lvl = pat.v[PR_SUN_LVL] * 220;
    sun_glow_amt = pat.v[PR_GLOW] * 327;
    sun_bright = pat.v[PR_SUN_BRIGHT] * 327;
    sun_swell_fall = (int32_t)fall_q24[swell_index()];
    sun_wave = pat.v[PR_SUN_WAVE];
    sun_pitch = sun_pitch_now();
    comet_lvl = pat.v[PR_COMET_LVL] * 300;
    comet_glide = pat.v[PR_GLIDE] ? (int32_t)(32767u / blocks_of(time_ms[glide_index()])) : Q15;
    comet_tail = pat.v[PR_TAIL] * 80 / 100;     /* (up to a third of a semitone apart) */
    comet_bright = pat.v[PR_COMET_BRIGHT] * 327;
    comet_wave = pat.v[PR_COMET_WAVE];
    comet_rel_fall = (int32_t)fall_q24[20u + pat.v[PR_RING] * 50u / 100u];
    lfo_inc = lfo_mhz() * 97392u / 1000u;
    lfo_on_now = pat.v[PR_LFO_ON];
    lfo_depth_q15 = pat.v[PR_LFO_DEPTH] * 327;
    lfo_target = pat.v[PR_LFO_TGT];
    lfo_shape = pat.v[PR_LFO_SHAPE];
    rev_size_q15 = pat.v[PR_SPACE] * 327;
    rev_mix_q15 = pat.v[PR_REVERB] * 327;
    echo_len = (int32_t)echo_samples();
    echo_mix_q15 = pat.v[PR_ECHO] * 327;
    echo_fb_q15 = 6000 + pat.v[PR_ECHO] * 180;
    level_q15 = 26000;
    arp_on = pat.v[PR_ARP_ON];
    arp_pattern = pat.v[PR_ARP_PAT];
    arp_rate = pat.v[PR_ARP_RATE];
    arp_octaves = pat.v[PR_ARP_OCT];
    arp_gate_q8 = pat.v[PR_ARP_GATE] * 256u / 100u;
    seq_rate = seq_div_ix[seqset.rate % 3u];
    seq_gate_q8 = seqset.gate * 256u / 100u;
    fx_bpm = bpm;
}

/* how many beats until the whole sky is back where it started (0: never quite) */
static uint32_t gcd32(uint32_t a, uint32_t b) { while (b) { uint32_t t = a % b; a = b; b = t; } return a; }
static uint32_t repeat_tenths(void)             /* in tenths of a beat */
{
    uint32_t L = 1, np = pat.v[PR_PLANETS], sp = pat.v[PR_SPEED] % SPEEDS;
    for (uint32_t i = 0; i < np && i < NP; i++) {
        if (pat.v[PR_ORBIT + i] >= KEPLER) return 0;
        uint32_t p = period_q8(i), g = gcd32(L, p);
        L = L / g * p;
        if (L > 9999u * 256u) return 0;
    }
    return L * speed_den[sp] * 10u / (256u * speed_num[sp]);
}

/* ---------------------------------------------------------------------------------------------- playing
 * The keys and MIDI go to the comet (ARP off) or into the held list the ARP plays from (ARP on). */
static uint8_t held_note[HELD_MAX], held_n;
static uint8_t rec_on;
#define EDIT_PAGES (NP + 2u)
#define SEL_SUN NP
#define SEL_COMET (NP + 1u)
static uint8_t sel = 0;                         /* the EDIT page (SELECT): a planet, the sun, the comet */
static const char *const sel_names[EDIT_PAGES] = {"PLANET 1", "PLANET 2", "PLANET 3", "PLANET 4", "PLANET 5", "SUN", "COMET"};

static void held_publish(void)
{
    held_pub.n = 0;
    for (uint8_t i = 0; i < held_n; i++) { held_pub.note[i] = held_note[i]; held_pub.pitch[i] = (int16_t)snap_pitch(held_note[i] + xpose); }
    held_pub.n = held_n;
    held_seq++;
}
static void held_add(uint8_t note)
{
    for (uint8_t i = 0; i < held_n; i++) if (held_note[i] == note) return;
    if (held_n < HELD_MAX) held_note[held_n++] = note;
    held_publish();
}
static void held_remove(uint8_t note)
{
    for (uint8_t i = 0; i < held_n; i++)
        if (held_note[i] == note) { for (uint8_t j = i; j + 1u < held_n; j++) held_note[j] = held_note[j + 1u]; held_n--; break; }
    held_publish();
}

static uint8_t down_map[128 / 8];
static uint32_t down_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < sizeof down_map; i++) for (uint8_t b = down_map[i]; b; b &= (uint8_t)(b - 1u)) n++;
    return n;
}
static void arp_take(uint8_t on, uint8_t note)
{
    uint8_t was_down = (down_map[note / 8u] >> (note % 8u)) & 1u;
    if (on && pat.v[PR_ARP_LATCH] && !down_count()) { held_n = 0; held_publish(); }
    if (on) down_map[note / 8u] |= (uint8_t)(1u << (note % 8u));
    else down_map[note / 8u] &= (uint8_t)~(1u << (note % 8u));
    if (on) held_add(note);
    else if (was_down && !pat.v[PR_ARP_LATCH]) held_remove(note);
}
static void arp_unlatch(void)
{
    uint8_t keep[HELD_MAX], n = 0;
    for (uint8_t i = 0; i < held_n; i++) if ((down_map[held_note[i] / 8u] >> (held_note[i] % 8u)) & 1u) keep[n++] = held_note[i];
    for (uint8_t i = 0; i < n; i++) held_note[i] = keep[i];
    held_n = n;
    held_publish();
}

static void seq_record(uint8_t note);
static void play(uint8_t on, uint8_t note)      /* a key or MIDI, through the ARP when it is on */
{
    uint32_t ch_out = midi_out_ch();
    if (on) midi_send(0x90u | ch_out, note, 100u);
    else midi_send(0x80u | ch_out, note, 0);
    if (pat.v[PR_ARP_ON]) arp_take(on, note);
    else note_send(on, note, snap_pitch(note), 0);
    if (on && rec_on) seq_record(note);
}

static void all_off(void)
{
    held_n = 0;
    for (uint32_t i = 0; i < sizeof down_map; i++) down_map[i] = 0;
    held_publish();
    note_send(2, 0, 0, 0);
}

static const char *message;
static uint32_t message_at;
static void say(const char *text) { message = text; message_at = fm1_ms; }

static void sky_set(uint8_t on)
{
    sky_on = on;
    say(on ? "THE SKY TURNS" : "THE SKY STANDS STILL");
}

static void motion_touch(uint8_t id, uint8_t before);
/* a key on a PLANET page: that planet moves to the ring of the key's note (the nearest), and rings */
static void tune_planet(uint32_t i, uint8_t note)
{
    int32_t want = snap_pitch(note), best_d = 0x7FFFFFFF;
    uint8_t best = pat.v[PR_DIST + i], before = best;
    for (uint32_t d = 1; d <= RINGS; d++) {
        int32_t e = ring_pitch(d) - want;
        if (e < 0) e = -e;
        if (e < best_d) { best_d = e; best = (uint8_t)d; }
    }
    pat.v[PR_DIST + i] = best;
    if (pat.v[PR_PLANETS] <= i) pat.v[PR_PLANETS] = (uint8_t)(i + 1u);
    motion_touch((uint8_t)(PR_DIST + i), before);
    p_pitch[i] = ring_pitch(best);
    p_hit |= 1u << i;
}

/* ---------------------------------------------------------------------------------------------------- SEQ */
static uint8_t rec_fresh;
static void seq_record(uint8_t note)
{
    if (clk_run && seq.n && seq_step_pub >= 0) { seq.note[seq_step_pub % seq.n] = note; return; }
    if (rec_fresh) { seq.n = 0; rec_fresh = 0; }
    if (seq.n < SEQ_MAX) { seq.note[seq.n] = note; seq.n++; }
}

/* ---------------------------------------------------------------------------------------------- MOTION
 * Four lanes, each one setting's moves over the loop (the SEQ's length, or two bars with no SEQ): 64 points, played
 * back in straight lines between them (a setting of a few choices: from choice to choice). A knob turned with REC on
 * and PLAY running is written into a lane (its own, or a free one); turned without REC, the lane lets go of it until
 * the loop comes round again. */
#define LANES 4u
#define PTS 64u
static struct { uint8_t id, suspended, pad[2]; uint8_t pt[PTS]; } lane[LANES] = {{0xFF}, {0xFF}, {0xFF}, {0xFF}};
static uint8_t writing = 0xFF;
static uint32_t writing_at, write_last;
static int32_t motion_pos_prev = -1;

static uint32_t motion_loop_ticks(void) { return seq.n ? seq.n * (uint32_t)arp_div[seq_rate % ARP_RATES] : 192u; }
static int32_t motion_pos(void)
{
    if (!clk_run || seqset.motion == MO_OFF) return -1;
    uint32_t L = motion_loop_ticks(), t = clk_tick;
    if (seqset.motion == MO_HALF) L *= 2u;
    if (seqset.motion == MO_DOUBLE) t *= 2u;
    int32_t p = (int32_t)((t % L) * PTS * 256u / L);
    return seqset.motion == MO_BACK ? (int32_t)(PTS * 256u) - 1 - p : p;
}
static uint32_t lanes_used(void) { uint32_t n = 0; for (uint32_t i = 0; i < LANES; i++) n += lane[i].id != 0xFF; return n; }

static void motion_touch(uint8_t id, uint8_t before)
{
    int32_t pos = motion_pos();
    uint32_t i;
    for (i = 0; i < LANES; i++) if (lane[i].id == id) break;
    if (!(rec_on && pos >= 0)) {
        if (i < LANES && pos >= 0) lane[i].suspended = 1;
        return;
    }
    if (i == LANES) {
        for (i = 0; i < LANES; i++) if (lane[i].id == 0xFF) break;
        if (i == LANES) { say("MOTION: 4 LANES FULL (HOLD REC: CLEAR)"); return; }
        lane[i].id = id;
        for (uint32_t k = 0; k < PTS; k++) lane[i].pt[k] = before;
    }
    if (writing != i) write_last = (uint32_t)pos >> 8;
    writing = (uint8_t)i;
    writing_at = fm1_ms;
    lane[i].suspended = 0;
}

static void motion_clear(void)
{
    for (uint32_t i = 0; i < LANES; i++) { lane[i].id = 0xFF; lane[i].suspended = 0; }
    writing = 0xFF;
}

static void motion_poll(uint32_t now)
{
    int32_t pos = motion_pos();
    if (pos < 0) { writing = 0xFF; motion_pos_prev = -1; return; }
    uint8_t wrapped = motion_pos_prev >= 0 && (seqset.motion == MO_BACK ? pos > motion_pos_prev : pos < motion_pos_prev);
    motion_pos_prev = pos;
    if (wrapped) for (uint32_t i = 0; i < LANES; i++) lane[i].suspended = 0;
    if (writing != 0xFF && (!rec_on || now - writing_at > 500u)) writing = 0xFF;
    uint32_t at = (uint32_t)pos >> 8;
    if (writing != 0xFF) {
        uint8_t v = pat.v[lane[writing].id];
        uint32_t k = write_last;
        for (uint32_t n = 0; n < PTS && k != at; n++) { k = seqset.motion == MO_BACK ? (k + PTS - 1u) % PTS : (k + 1u) % PTS; lane[writing].pt[k] = v; }
        lane[writing].pt[at] = v;
        write_last = at;
    }
    for (uint32_t i = 0; i < LANES; i++) {
        if (lane[i].id == 0xFF || lane[i].suspended || i == writing) continue;
        int32_t a = lane[i].pt[at], b = lane[i].pt[(at + 1u) % PTS], f = pos & 255;
        if (seqset.motion == MO_BACK) b = lane[i].pt[(at + PTS - 1u) % PTS], f = 255 - f;
        int32_t v = a + (((b - a) * f + 128) >> 8);
        if (param_discrete(lane[i].id)) v = f < 128 ? a : b;
        uint8_t id = lane[i].id;
        pat.v[id] = (uint8_t)clampi(v, pdef[id].lo, pdef[id].hi);
    }
}

/* ---------------------------------------------------------------------------------------------- MIDI in */
static uint8_t midi_held[128 / 8];
static void live_note(uint32_t on, uint32_t note, uint32_t vel)
{
    (void)vel;
    note &= 127u;
    if (on) midi_held[note / 8u] |= (uint8_t)(1u << (note % 8u));
    else midi_held[note / 8u] &= (uint8_t)~(1u << (note % 8u));
    if (pat.v[PR_ARP_ON]) arp_take((uint8_t)on, (uint8_t)note);
    else note_send((uint8_t)on, (uint8_t)note, snap_pitch((int32_t)note), 0);
    if (on && rec_on) seq_record((uint8_t)note);
}
static void live_panic(void)
{
    for (uint32_t i = 0; i < sizeof midi_held; i++) midi_held[i] = 0;
    all_off();
}
static void midi_cc(uint32_t n, uint32_t v)
{
    if (n == 1u) { pat.v[PR_LFO_DEPTH] = (uint8_t)(v * 100u / 127u); if (v) pat.v[PR_LFO_ON] = 1; }   /* the mod wheel */
    if (n == 20u) pat.v[PR_SPEED] = (uint8_t)(v * SPEEDS / 128u);
    if (n == 21u) pat.v[PR_LINEUP] = (uint8_t)(v * 100u / 127u);
    if (n == 22u) pat.v[PR_DCW] = (uint8_t)(v * 100u / 127u);
    if (n == 23u) pat.v[PR_RING] = (uint8_t)(v * 100u / 127u);
    if (n == 24u) pat.v[PR_PLANETS] = (uint8_t)(1u + v * NP / 128u);
    if (n == 80u && (v >= 64u) != sky_on) sky_set(v >= 64u);                     /* CC 80: the sky turns */
    if (n == 81u && v >= 64u) sky_reset = 1;                                      /* CC 81: back to the START */
}

/* -------------------------------------------------------------------------------------------- the screen
 * As LOOPHEADS, BUOY, SWELL, SINEFX, LARSEN, SKIRL, ROSIN (TELLURION takes its pages from ROSIN): IBM Plex Mono, the title and the battery on top, the SOUND
 * LINE under it on every page, a picture, the four knobs numbered underneath, a hint at the bottom. TELLURION's colours:
 * brass for the instrument, gold for the sun, white for the comet, a colour for each planet. */
#include "ui_font.h"
#include "tellurion_boot_logo.h"

#define C_BG RGB(17, 21, 29)
#define C_INK RGB(236, 230, 214)
#define C_INK_DIM RGB(120, 118, 112)
#define C_BRASS RGB(232, 184, 96)
#define C_BRASS_DIM RGB(110, 86, 44)
#define C_SUN RGB(255, 196, 64)
#define C_SUN_DIM RGB(150, 96, 30)
#define C_COMET RGB(232, 240, 255)
#define C_RED RGB(255, 92, 72)
#define C_OFF RGB(136, 142, 158)
#define C_RULE RGB(40, 46, 64)
#define C_GRAPH RGB(28, 34, 46)
#define UI_LEFT 15u
#define UI_WIDTH 210u
#define UI_FOOTER_Y 218u
#define UI_BATTERY_WIDTH 27u
#define LINE_Y 46u
#define PIC_Y 66u
#define PIC_H 64u
#define ROW_Y 136u
#define ROW_H 19u
#define BOOT_LOGO_MS 1800u

static const uint16_t planet_colour[NP] = {RGB(150, 200, 255), RGB(255, 214, 140), RGB(120, 220, 170), RGB(255, 120, 96),
                                           RGB(200, 150, 255)};
enum { P_HOME, P_FX, P_EDIT, P_ENV, P_LFO, P_ARP, P_SEQ, P_GLO };
static uint8_t glo_page2;
static uint32_t conj_seen, conj_at = 0x80000000u, conj_mask_now;   /* the last conjunction, for the lines */

static void ui_text(uint32_t x, uint32_t y, uint32_t width, const felucca_font_t *font, const char *text, uint16_t color, int align)
{
    draw_text_box_bg(x, y, width, font, text, color, align, C_BG);
}
static void ui_divider(uint32_t y, uint16_t color) { lcd_fill(UI_LEFT, y, UI_WIDTH, 1, color); }
static void ui_footer(const char *hint, uint16_t color) { ui_text(UI_LEFT, UI_FOOTER_Y, UI_WIDTH, &UI_SMALL, hint, color, 1); }

static void ui_row(uint32_t knob, const char *label, const char *value, uint16_t value_colour)
{
    char n[3] = {(char)('1' + knob), ' ', 0};
    cv_begin(UI_WIDTH, UI_BODY.h, C_BG);
    if (*label || *value) {
        int32_t x = cv_text(0, 0, &UI_BODY, n, C_OFF, C_BG);
        if (*label) x = cv_text(x, 0, &UI_BODY, label, C_INK, C_BG);
        int32_t w = text_w(&UI_BODY, value);
        if (w <= (int32_t)UI_WIDTH - x) cv_text((int32_t)UI_WIDTH - w, 0, &UI_BODY, value, value_colour, C_BG);
        else cv_text((int32_t)UI_WIDTH - text_w(&UI_SMALL, value), ((int32_t)UI_BODY.h - (int32_t)UI_SMALL.h) / 2, &UI_SMALL, value, value_colour, C_BG);
    }
    cv_blit(UI_LEFT, ROW_Y + knob * ROW_H);
}

#if !BOARD_SMK37
static uint8_t read_battery_level(uint32_t now)
{
    static uint32_t last_read;
    static int32_t average;
    static uint8_t level = UINT8_MAX;
    if (now - last_read >= 250u) {
        last_read = now;
        int32_t raw = fm1_adc_read(FM1_ADC_BATT);
        if (raw > 0) {
            average = average ? average + (raw * 16 - average) / 4 : raw * 16;
            level = average >= 591 * 16 ? 3 : average >= 561 * 16 ? 2 : average >= 531 * 16 ? 1 : 0;
        }
    }
    return level;
}

static void draw_battery(uint8_t level)
{
    uint16_t outline = level == UINT8_MAX ? C_RULE : C_OFF;
    cv_begin(UI_BATTERY_WIDTH, 12, C_BG);
    cv_rect(0, 0, 24, 12, outline);
    cv_rect(1, 1, 22, 10, C_BG);
    cv_rect(24, 4, 3, 4, outline);
    if (level != UINT8_MAX)
        for (uint32_t i = 0; i < level; i++) cv_rect(3 + i * 6, 3, 5, 6, C_BRASS);
    cv_blit(UI_LEFT + UI_WIDTH - UI_BATTERY_WIDTH, 17);
}
#endif

static void draw_boot_logo(void)
{
    lcd_fill(0, 0, 240, 240, C_BG);
    uint32_t run = 0, remaining = 0;
    uint16_t color = 0;
    for (uint32_t y = 0; y < BOOT_LOGO_HEIGHT; y += cv_h) {
        cv_begin(BOOT_LOGO_WIDTH, BOOT_LOGO_HEIGHT - y, C_BG);
        uint16_t *pixel = cv_px;
        uint32_t pixels = cv_w * cv_h;
        while (pixels) {
            if (!remaining) {
                remaining = boot_logo_runs[run++];
                color = swap16(boot_logo_runs[run++]);
            }
            uint32_t count = remaining < pixels ? remaining : pixels;
            remaining -= count;
            pixels -= count;
            while (count--) *pixel++ = color;
        }
        cv_blit(BOOT_LOGO_X, BOOT_LOGO_Y + y);
    }
    ui_text(UI_LEFT, 214, UI_WIDTH, &UI_SMALL, "v" APP_VER, C_OFF, 1);
}

static void fmt(char *b, int32_t v, const char *unit) { put_str(put_num(b, v, 0), unit); }
static void fmt_ms(char *b, uint32_t ms)
{
    if (ms < 1000u) { fmt(b, (int32_t)ms, " MS"); return; }
    char *p = put_num(b, (int32_t)(ms / 1000u), 0);
    if (ms < 10000u && ms % 1000u) { *p++ = '.'; *p++ = (char)('0' + ms % 1000u / 100u); }
    put_str(p, " S");
}
static void fmt_hz(char *b, uint32_t mhz)
{
    char *p;
    if (mhz < 1000u) { p = put_str(b, "0."); *p++ = (char)('0' + mhz / 100u); *p++ = (char)('0' + mhz / 10u % 10u); put_str(p, " HZ"); return; }
    p = put_num(b, (int32_t)(mhz / 1000u), 0);
    *p++ = '.'; *p++ = (char)('0' + mhz % 1000u / 100u);
    put_str(p, " HZ");
}
static char *put_note(char *b, int32_t pitch)   /* "A3" (the nearest note, CONCERT taken out) */
{
    int32_t n = (pitch - set.concert * 256 / 100 + 128) >> 8;
    if (n < 0) n = 0;
    char *p = put_str(b, pc_names[n % 12]);
    return put_num(p, n / 12 - 1, 0);
}
static char *put_beats(char *b, uint32_t q8)    /* "1/2 BEAT", "3 BEATS", "2.5 BEATS" */
{
    if (q8 == 128u) return put_str(b, "1/2 BEAT");
    if (q8 == 192u) return put_str(b, "3/4 BEAT");
    char *p = put_num(b, (int32_t)(q8 >> 8), 0);
    uint32_t f = (q8 & 255u) * 10u / 256u;
    if (f) { *p++ = '.'; *p++ = (char)('0' + f); }
    return put_str(p, q8 == 256u ? " BEAT" : " BEATS");
}

static void cv_disc(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    for (int32_t dy = -r; dy <= r; dy++)
        for (int32_t dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r + r / 2) cv_pset(cx + dx, cy + dy, c);
}
static void cv_ring(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    for (int32_t dy = -r; dy <= r; dy++)
        for (int32_t dx = -r; dx <= r; dx++) {
            int32_t d = dx * dx + dy * dy;
            if (d <= r * r + r && d >= (r - 1) * (r - 1)) cv_pset(cx + dx, cy + dy, c);
        }
}
static uint32_t isqrt32(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return r;
}
static uint16_t blend(uint16_t a, uint16_t b, int32_t t)   /* RGB565: a .. b, t 0 .. 256 */
{
    t = clampi(t, 0, 256);
    int32_t ra = a >> 11, ga = (a >> 5) & 63, ba = a & 31, rb = b >> 11, gb = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((ra + (rb - ra) * t / 256) << 11) | ((ga + (gb - ga) * t / 256) << 5) | (ba + (bb - ba) * t / 256));
}

/* --- values as words */
static void fmt_param(char *b, uint8_t id)
{
    uint8_t v = pat.v[id];
    if (id >= PR_ORBIT && id < PR_ORBIT + NP) {
        if (v >= KEPLER) { put_beats(put_str(b, "KEPLER "), period_q8(id - PR_ORBIT)); return; }
        put_beats(b, orbit_q8[v]);
        return;
    }
    if (id >= PR_DIST && id < PR_DIST + NP) { put_note(put_str(put_num(put_str(b, "RING "), v, 0), "  "), ring_pitch(v)); return; }
    if (id >= PR_START && id < PR_START + NP) {
        if (!v) { put_str(b, "IN FRONT"); return; }
        if (v == STARTS / 2u) { put_str(b, "BEHIND THE SUN"); return; }
        uint32_t n = v, d = STARTS;
        while (!(n & 1u)) { n >>= 1; d >>= 1; }
        put_str(put_num(put_str(put_num(b, (int32_t)n, 0), "/"), (int32_t)d, 0), " ON");
        return;
    }
    if (id >= PR_WAVE && id < PR_WAVE + NP) { put_str(b, wave_names[v % WAVES]); return; }
    switch (id) {
    case PR_SYSTEM: put_str(put_str(b, systems[v % SYSTEMS].name), system_kept() ? "" : "*"); return;
    case PR_PLANETS: fmt(b, v, v == 1u ? " PLANET" : " PLANETS"); return;
    case PR_SPEED: put_str(b, speed_names[v % SPEEDS]); return;
    case PR_LINEUP: if (!v) put_str(b, "OFF"); else fmt(b, v, "%"); return;
    case PR_SUN_WAVE: case PR_COMET_WAVE: put_str(b, wave_names[v % WAVES]); return;
    case PR_SWELL: fmt_ms(b, time_ms[swell_index()]); return;
    case PR_GLIDE: if (!v) put_str(b, "OFF"); else fmt_ms(b, time_ms[glide_index()]); return;
    case PR_TAIL: if (!v) put_str(b, "OFF"); else fmt(put_str(b, "+"), v * 80 / 256, " CENTS"); return;
    case PR_ATK: fmt_ms(b, time_ms[v * 70u / 100u]); return;
    case PR_RING: fmt_ms(b, time_ms[ring_index(NP)]); return;
    case PR_DCW_FALL: fmt_ms(b, time_ms[dcw_fall_index()]); return;
    case PR_ECHO_TIME: put_str(b, echo_time_names[v % ECHO_TIMES]); return;
    case PR_LFO_TGT: put_str(b, lfo_target_names[v % LFO_TARGETS]); return;
    case PR_LFO_RATE: fmt_hz(b, lfo_mhz()); return;
    case PR_LFO_SHAPE: put_str(b, lfo_shape_names[v % LFO_SHAPES]); return;
    case PR_ARP_PAT: put_str(b, arp_pattern_names[v % ARP_PATTERNS]); return;
    case PR_ARP_RATE: put_str(b, arp_rate_names[v % ARP_RATES]); return;
    case PR_ARP_OCT: fmt(b, v, v == 1u ? " OCTAVE" : " OCTAVES"); return;
    default: fmt(b, v, "%"); return;
    }
}
static const char *param_label(uint8_t id)
{
    if (id >= PR_ORBIT && id < PR_ORBIT + NP) return "ORBIT";
    if (id >= PR_DIST && id < PR_DIST + NP) return "DISTANCE";
    if (id >= PR_MASS && id < PR_MASS + NP) return "MASS";
    if (id >= PR_START && id < PR_START + NP) return "START";
    if (id >= PR_WAVE && id < PR_WAVE + NP) return "WAVE";
    switch (id) {
    case PR_SYSTEM: return "SYSTEM";
    case PR_PLANETS: return "PLANETS";
    case PR_SPEED: return "SPEED";
    case PR_LINEUP: return "LINE UP";
    case PR_SUN_LVL: case PR_COMET_LVL: return "LEVEL";
    case PR_GLOW: return "GLOW";
    case PR_SUN_BRIGHT: case PR_COMET_BRIGHT: return "BRIGHT";
    case PR_SWELL: return "SWELL";
    case PR_SUN_WAVE: case PR_COMET_WAVE: return "WAVE";
    case PR_GLIDE: return "GLIDE";
    case PR_TAIL: return "TAIL";
    case PR_ATK: return "ATTACK";
    case PR_RING: return "RING";
    case PR_DCW: return "DCW";
    case PR_DCW_FALL: return "DCW FALL";
    case PR_SPACE: return "SPACE";
    case PR_REVERB: return "REVERB";
    case PR_ECHO_TIME: return "ECHO TIME";
    case PR_ECHO: return "ECHO";
    case PR_LFO_TGT: return "TARGET";
    case PR_LFO_RATE: case PR_ARP_RATE: return "RATE";
    case PR_LFO_DEPTH: return "DEPTH";
    case PR_LFO_SHAPE: return "SHAPE";
    case PR_LFO_ON: return "LFO";
    case PR_ARP_PAT: return "PATTERN";
    case PR_ARP_OCT: return "RANGE";
    case PR_ARP_GATE: return "GATE";
    default: return "ARP";
    }
}

/* --- the SOUND LINE, on every page: the sound's name, the sky (turning or still), the output level */
static void draw_sound_line(void)
{
    char b[32];
    cv_begin(UI_WIDTH, 16, C_BG);
    preset_name(preset, b);
    int32_t x = cv_text(0, 1, &UI_SMALL, b, C_INK, C_BG);
    char s[24];
    fmt_param(s, PR_SYSTEM);
    if (x + 8 + text_w(&UI_SMALL, s) < (int32_t)UI_WIDTH - 46) cv_text(x + 8, 1, &UI_SMALL, s, C_BRASS, C_BG);
    /* the sky: a little sun with a planet round it, turning while the sky turns */
    int32_t sx = (int32_t)UI_WIDTH - 38, sy = 8;
    cv_disc(sx, sy, 2, sky_on ? C_SUN : C_INK_DIM);
    uint32_t ph = p_ph_pub[0];
    cv_pset(sx + sinq(ph) * 6 / 32768, sy + cosq(ph) * 4 / 32768, sky_on ? planet_colour[0] : C_INK_DIM);
    int32_t w = 26, x0 = (int32_t)UI_WIDTH - w, lv = clampi(out_lev_pub * w / 20000, 0, w);
    cv_rect(x0, 6, w, 5, C_GRAPH);
    cv_rect(x0, 6, lv, 5, lim_pub < 24000 ? C_RED : C_BRASS_DIM);
    cv_rect(x0 + 12000 * w / 20000, 3, 1, 11, C_OFF);
    cv_blit(UI_LEFT, LINE_Y);
}

/* --- the sky as you see it, a little from above: the sun in the middle, the planets' rings round it (squashed: you
 * look at them from the side), the planets on them. The front of a ring is nearest you, at the bottom: the dotted
 * line from the sun down to you is where a planet rings. Lines from the sun: a conjunction, just now. */
#define SKY_CX 105
#define SKY_CY 30
static int32_t sky_rx(uint32_t d) { return 8 + (int32_t)d * 6; }
static int32_t sky_ry(uint32_t d) { return sky_rx(d) * 29 / 100; }
static void planet_xy(uint32_t i, int32_t *x, int32_t *y)
{
    uint32_t d = pat.v[PR_DIST + i], ph = p_ph_pub[i];
    *x = SKY_CX + sinq(ph) * sky_rx(d) / 32768;
    *y = SKY_CY + cosq(ph) * sky_ry(d) / 32768;
}
static void draw_planet(uint32_t i, uint8_t hl)
{
    int32_t x, y, env = p_env_pub[i];
    planet_xy(i, &x, &y);
    uint16_t pc = planet_colour[i];
    uint8_t back = cosq(p_ph_pub[i]) < 0;
    int32_t r = 2 + pat.v[PR_MASS + i] / 40;
    uint16_t c = blend(blend(C_BG, pc, back ? 110 : 160), pc, env * 256 / 18000);
    cv_disc(x, y, r, c);
    if (env > 12000) cv_ring(x, y, r + 2, blend(C_BG, pc, (env - 12000) * 256 / 16000));
    if (hl) cv_ring(x, y, r + 3, C_INK);
}
static void draw_sky(int32_t hl)                /* hl: a planet to show (0..4), SEL_SUN, or -1 */
{
    uint32_t np = pat.v[PR_PLANETS];
    /* the rings */
    for (uint32_t i = 0; i < np && i < NP; i++) {
        uint32_t d = pat.v[PR_DIST + i];
        int32_t rx = sky_rx(d), ry = sky_ry(d), n = 24 + rx;
        uint16_t c = (int32_t)i == hl ? blend(C_BG, planet_colour[i], 200) : blend(C_GRAPH, C_BRASS, 110);
        for (int32_t k = 0; k < n; k++) {
            uint32_t a = (uint32_t)k * (0xFFFFFFFFu / (uint32_t)n);
            cv_pset(SKY_CX + sinq(a) * rx / 32768, SKY_CY + cosq(a) * ry / 32768, c);
        }
    }
    /* where a planet rings: the line from the sun to you */
    for (int32_t y = SKY_CY + 8; y < (int32_t)PIC_H; y += 3) cv_pset(SKY_CX, y, C_BRASS_DIM);
    /* the planets behind the sun, the sun, the conjunction's lines, the planets in front */
    for (uint32_t i = 0; i < np && i < NP; i++) if (cosq(p_ph_pub[i]) < 0) draw_planet(i, (int32_t)i == hl);
    int32_t g = glow_pub, r = 5 + g * 4 / 32768;
    if (g > 3000) cv_ring(SKY_CX, SKY_CY, r + 3, blend(C_BG, C_SUN, g * 180 / 32768));
    cv_disc(SKY_CX, SKY_CY, r, blend(C_SUN_DIM, C_SUN, 100 + g * 156 / 32768));
    if (hl == (int32_t)SEL_SUN) cv_ring(SKY_CX, SKY_CY, r + 5, C_INK);
    if (fm1_ms - conj_at < 450u)
        for (uint32_t i = 0; i < np && i < NP; i++)
            for (uint32_t j = i + 1u; j < np && j < NP; j++) {
                if (!(conj_mask_now & pair_bit(i, j))) continue;
                uint32_t o = pat.v[PR_DIST + i] > pat.v[PR_DIST + j] ? i : j;
                int32_t x, y;
                planet_xy(o, &x, &y);
                cv_line(SKY_CX, SKY_CY, x, y, C_INK);
            }
    for (uint32_t i = 0; i < np && i < NP; i++) if (cosq(p_ph_pub[i]) >= 0) draw_planet(i, (int32_t)i == hl);
}

/* --- HOME: the sky; how long until it all comes round again */
static void draw_home_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    draw_sky(-1);
    char b[24];
    uint32_t t = repeat_tenths();
    if (!sky_on) put_str(b, "STANDING STILL");
    else if (!t) put_str(b, "NEVER TWICE");
    else {
        char *p = put_num(put_str(b, "EVERY "), (int32_t)(t / 10u), 0);
        if (t % 10u) { *p++ = '.'; *p++ = (char)('0' + t % 10u); }
        put_str(p, t == 10u ? " BEAT" : " BEATS");
    }
    cv_text(0, PIC_H - 12, &UI_SMALL, b, sky_on ? C_OFF : C_BRASS, C_BG);
    if (comet_pub >= 0) {                       /* the comet, flying across, its tail behind it */
        int32_t cx = clampi((comet_pub - 40 * 256) * (int32_t)UI_WIDTH / (48 * 256), 6, (int32_t)UI_WIDTH - 4);
        for (int32_t k = 1; k < 7; k++) cv_pset(cx - k * 3, 3 + k / 3, blend(C_BG, C_COMET, 220 - k * 30));
        cv_disc(cx, 3, 1, C_COMET);
    }
    cv_blit(UI_LEFT, PIC_Y);
}

static void param_row(uint32_t knob, uint8_t id, uint16_t colour)
{
    char v[24];
    fmt_param(v, id);
    ui_row(knob, param_label(id), v, colour);
}

static void draw_home_rows(void)
{
    param_row(0, PR_SYSTEM, C_BRASS);
    param_row(1, PR_PLANETS, C_INK);
    param_row(2, PR_SPEED, C_INK);
    param_row(3, PR_LINEUP, pat.v[PR_LINEUP] ? C_SUN : C_OFF);
}

/* --- EDIT: a planet, the sun, the comet: its note big, what it does, and its WAVE (two cycles, bent as at a strike) */
static void draw_wave(uint32_t wave, int32_t bend, int32_t x0, int32_t w, int32_t top, int32_t h, uint16_t c)
{
    voice_t v = {0, 0, 60 * 256, Q15};
    vblock_t vb;
    pd_setup(&vb, &v, wave, bend, Q15);
    int32_t prev = 0, mid = top + h / 2;
    for (int32_t x = 0; x < w; x++) {
        uint32_t ph = (uint32_t)x * (0xFFFFFFFFu / (uint32_t)w) * 2u;
        int32_t y = mid - clampi(pd_wave(&vb, ph), -32767, 32767) * (h / 2 - 1) / 32768;
        if (x) cv_line(x0 + x - 1, prev, x0 + x, y, c);
        prev = y;
    }
}
static void draw_edit_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    char b[24];
    int32_t wx = 104, ww = (int32_t)UI_WIDTH - wx;
    uint32_t wave;
    uint16_t c;
    int32_t bend;
    if (sel < NP) {
        uint32_t i = sel;
        c = planet_colour[i];
        wave = pat.v[PR_WAVE + i];
        bend = pat.v[PR_DCW] * 327;
        uint8_t in_sky = i < pat.v[PR_PLANETS];
        cv_text(0, 0, &UI_SMALL, in_sky ? "RINGS EVERY" : "NOT IN SKY", in_sky ? C_OFF : C_RED, C_BG);
        put_beats(b, period_q8(i) * speed_den[pat.v[PR_SPEED] % SPEEDS] / speed_num[pat.v[PR_SPEED] % SPEEDS]);
        cv_text(0, 12, &UI_SMALL, b, C_INK, C_BG);
        put_note(b, ring_pitch(pat.v[PR_DIST + i]));
        cv_text(0, 26, &UI_LARGE, b, in_sky ? c : C_INK_DIM, C_BG);
        /* where it is on its way round: the bar fills up to the next time it rings */
        uint32_t f = (p_ph_pub[i] >> 16) * 92u >> 16;
        cv_rect(0, 54, 92, 4, C_GRAPH);
        if (in_sky) cv_rect(0, 54, (int32_t)f, 4, blend(C_BG, c, 120 + p_env_pub[i] * 136 / 32768));
    } else if (sel == SEL_SUN) {
        c = C_SUN;
        wave = pat.v[PR_SUN_WAVE];
        bend = pat.v[PR_SUN_BRIGHT] * 327 + mul15(glow_pub, Q15 - pat.v[PR_SUN_BRIGHT] * 327);
        cv_text(0, 0, &UI_SMALL, "IT HUMS", C_OFF, C_BG);
        put_note(b, sun_pitch_now());
        cv_text(0, 12, &UI_LARGE, b, C_SUN, C_BG);
        cv_text(0, 40, &UI_SMALL, pat.v[PR_GLOW] ? "IT GLOWS" : "NEVER GLOWS", C_INK, C_BG);
        cv_rect(0, 54, 92, 4, C_GRAPH);
        cv_rect(0, 54, glow_pub * 92 / 32768, 4, C_SUN);
    } else {
        c = C_COMET;
        wave = pat.v[PR_COMET_WAVE];
        bend = pat.v[PR_COMET_BRIGHT] * 327;
        cv_text(0, 0, &UI_SMALL, "KEYS PLAY IT", C_OFF, C_BG);
        if (comet_pub >= 0) put_note(b, comet_pub); else put_str(b, "-");
        cv_text(0, 12, &UI_LARGE, b, comet_pub >= 0 ? C_COMET : C_INK_DIM, C_BG);
        char *p = put_str(b, "OCTAVE ");
        if (set.octave) put_num(p, set.octave, 1); else put_str(p, "0");
        cv_text(0, 40, &UI_SMALL, b, C_INK, C_BG);
        if (pat.v[PR_TAIL]) cv_text(0, 52, &UI_SMALL, "WITH A TAIL", C_OFF, C_BG);
    }
    cv_text(wx, 0, &UI_SMALL, wave_names[wave % WAVES], c, C_BG);
    cv_rect(wx, 14 + (PIC_H - 14) / 2, ww, 1, C_RULE);
    draw_wave(wave, bend, wx, ww, 14, PIC_H - 14, c);
    cv_blit(UI_LEFT, PIC_Y);
}

static int8_t knob_param(uint8_t page, uint32_t k);
static void draw_edit_rows(void)
{
    uint16_t c = sel < NP ? planet_colour[sel] : sel == SEL_SUN ? C_SUN : C_COMET;
    for (uint32_t k = 0; k < 4u; k++) param_row(k, (uint8_t)knob_param(P_EDIT, k), c);
}

/* --- ENV: a planet's note over three seconds: how loud (filled), how bright (the line) */
static void draw_env_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t W = (int32_t)UI_WIDTH, base = PIC_H - 2, H = PIC_H - 16;
    uint32_t atk_ms = time_ms[pat.v[PR_ATK] * 70u / 100u];
    int64_t a = 0, br = (int64_t)1 << 24;
    uint8_t rung = 0;
    int32_t prev_b = base - H;
    uint32_t fall = fall_q24[ring_index(2)], bfall = fall_q24[dcw_fall_index()];
    int32_t dcw = pat.v[PR_DCW];
    cv_rect(0, base, W, 1, C_RULE);
    for (int32_t x = 0; x < W; x++) {
        uint32_t t_ms = (uint32_t)x * 3000u / (uint32_t)W;
        if (t_ms < atk_ms) a = (int64_t)((t_ms << 16) / atk_ms) << 8;
        else if (!rung) { a = (int64_t)1 << 24; rung = 1; }
        else for (uint32_t k = 0; k < 39u; k++) a = (a * fall) >> 24;   /* (a pixel: 14.3 ms, 39 blocks) */
        int32_t h = (int32_t)((a * H) >> 24);
        if (h) cv_rect(x, base - h, 1, h, blend(C_GRAPH, planet_colour[0], 90 + h * 120 / H));
        for (uint32_t k = 0; k < 39u; k++) br = (br * bfall) >> 24;
        int32_t by = base - (int32_t)((br * H) >> 24) * dcw / 100 - 1;
        if (x) cv_line(x - 1, prev_b, x, by, C_INK);
        prev_b = by;
    }
    cv_text(0, 0, &UI_SMALL, "LOUD", planet_colour[0], C_BG);
    cv_text(40, 0, &UI_SMALL, "BRIGHT", C_INK, C_BG);
    cv_text(W - text_w(&UI_SMALL, "3 S"), 0, &UI_SMALL, "3 S", C_OFF, C_BG);
    cv_blit(UI_LEFT, PIC_Y);
}

/* --- FX: the space (an arch, wider for a bigger SPACE, filled by REVERB) and the echo's repeats */
static void draw_fx_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t base = PIC_H - 4, W = (int32_t)UI_WIDTH;
    int32_t r = 14 + pat.v[PR_SPACE] * 28 / 100, cx = 50;
    uint16_t c = blend(C_GRAPH, C_BRASS, 60 + pat.v[PR_REVERB] * 196 / 100);
    for (int32_t dx = -r; dx <= r; dx++) {
        int32_t hgt = (int32_t)isqrt32((uint32_t)(r * r - dx * dx));
        cv_rect(cx + dx, base - hgt, 1, 2, c);
    }
    cv_rect(0, base, W, 1, C_RULE);
    int32_t step = 10 + pat.v[PR_ECHO_TIME] * 5, x = 108, h = 26;
    cv_rect(x, base - h, 5, h, C_INK);
    x += step;
    h = 4 + 22 * pat.v[PR_ECHO] / 100;
    int32_t fb = 6000 + pat.v[PR_ECHO] * 180;
    for (uint32_t k = 0; k < 12u && x < W - 5 && h > 1 && pat.v[PR_ECHO]; k++) {
        cv_rect(x, base - h, 5, h, C_BRASS);
        x += step;
        h = h * fb >> 15;
    }
    cv_text(0, 0, &UI_SMALL, "SPACE", C_OFF, C_BG);
    cv_text(108, 0, &UI_SMALL, "ECHO", C_OFF, C_BG);
    cv_blit(UI_LEFT, PIC_Y);
}

/* --- LFO: its shape, a dot where it is */
static int32_t lfo_shape_at(uint32_t ph, uint8_t shape)
{
    switch (shape) {
    case LS_TRIANGLE: { int32_t t = (int32_t)(ph >> 16); return t < 32768 ? t * 2 - 32767 : (65535 - t) * 2 - 32767; }
    case LS_SQUARE: return ph < 0x80000000u ? 32767 : -32767;
    case LS_RANDOM: { uint32_t s = (ph >> 29) * 2654435761u; return (int32_t)(s >> 16) - 32768; }
    default: return sinq(ph);
    }
}
static void draw_lfo_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    uint8_t shape = pat.v[PR_LFO_SHAPE];
    int32_t mid = PIC_H / 2, depth = pat.v[PR_LFO_ON] ? pat.v[PR_LFO_DEPTH] : 0, prev = mid, amp = depth ? 4 + depth * 24 / 100 : 14;
    uint16_t c = depth ? C_INK : C_INK_DIM;
    for (uint32_t x = 0; x < UI_WIDTH; x++) {
        int32_t y = mid - lfo_shape_at(x * (0xFFFFFFFFu / UI_WIDTH), shape) * amp / 32768;
        if (x) cv_line((int32_t)x - 1, prev, (int32_t)x, y, c);
        prev = y;
    }
    uint32_t ph = lfo_ph_pub;
    int32_t x = (int32_t)((ph >> 16) * UI_WIDTH >> 16);
    cv_disc(x, mid - lfo_shape_at(ph, shape) * amp / 32768, 3, C_BRASS);
    cv_blit(UI_LEFT, PIC_Y);
}

/* --- ARP: the held notes as a row of steps, the one sounding lit */
static void draw_arp_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    uint32_t n = held_n, oct = pat.v[PR_ARP_OCT], len = n * oct;
    if (!pat.v[PR_ARP_ON]) cv_text(0, 20, &UI_SMALL, "ARP: START (THEN HOLD KEYS)", C_BRASS, C_BG);
    else if (!n) cv_text(0, 20, &UI_SMALL, "HOLD SOME KEYS", C_OFF, C_BG);
    else {
        if (len > 24u) len = 24u;
        int32_t cw = (int32_t)UI_WIDTH / (int32_t)(len ? len : 1u);
        if (cw > 24) cw = 24;
        int32_t lo = 999, hi = -999;
        for (uint32_t i = 0; i < n; i++) { if (held_note[i] < lo) lo = held_note[i]; if (held_note[i] > hi) hi = held_note[i]; }
        hi += 12 * ((int32_t)oct - 1);
        uint8_t srt[HELD_MAX];
        for (uint32_t i = 0; i < n; i++) srt[i] = held_note[i];
        if (pat.v[PR_ARP_PAT] != AP_ORDER)
            for (uint32_t i = 1; i < n; i++) { uint8_t t = srt[i]; int32_t j = (int32_t)i - 1; while (j >= 0 && srt[j] > t) { srt[j + 1] = srt[j]; j--; } srt[j + 1] = t; }
        for (uint32_t i = 0; i < len; i++) {
            int32_t note = srt[i % n] + 12 * (int32_t)(i / n);
            int32_t y = PIC_H - 6 - (note - lo) * (PIC_H - 24) / (hi - lo ? hi - lo : 1);
            uint8_t cur = arp_step_pub == (int32_t)i;
            cv_rect((int32_t)i * cw + 1, y, cw - 2, 5, cur ? C_COMET : C_BRASS_DIM);
        }
    }
    if (pat.v[PR_ARP_ON] && n) cv_text(0, 0, &UI_SMALL, "IT PLAYS THE COMET", C_OFF, C_BG);
    cv_blit(UI_LEFT, PIC_Y);
}

/* --- SEQ: the steps on top, the motion lanes under them */
static uint16_t lane_colour(uint8_t id)
{
    for (uint32_t i = 0; i < NP; i++)
        if (id == PR_ORBIT + i || id == PR_DIST + i || id == PR_MASS + i || id == PR_START + i || id == PR_WAVE + i) return planet_colour[i];
    if (id >= PR_SUN_LVL && id <= PR_SUN_WAVE) return C_SUN;
    if (id >= PR_COMET_LVL && id <= PR_COMET_WAVE) return C_COMET;
    return C_BRASS;
}
static void draw_seq_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t ntop = 0, nh = 30;
    if (!seq.n) {
        cv_text(0, 2, &UI_SMALL, rec_on ? "PLAY NOTES, ONE BY ONE" : "NOTES: REC, THEN KEYS", rec_on ? C_BRASS : C_OFF, C_BG);
        if (!lanes_used()) cv_text(0, 16, &UI_SMALL, "MOTION: PLAY, REC, TURN KNOBS", C_OFF, C_BG);
    } else {
        int32_t lo = 127, hi = 0;
        for (uint32_t i = 0; i < seq.n; i++) if (seq.note[i]) { if (seq.note[i] < lo) lo = seq.note[i]; if (seq.note[i] > hi) hi = seq.note[i]; }
        uint32_t shown = (seq.n + 7u) & ~7u;
        int32_t cw = (int32_t)UI_WIDTH / (int32_t)shown;
        for (uint32_t i = 0; i < shown; i++) {
            int32_t x = (int32_t)i * cw;
            uint8_t cur = seq_step_pub == (int32_t)i;
            if (i >= seq.n) { cv_rect(x + 1, ntop + nh - 2, cw - 2, 1, C_RULE); continue; }
            if (!seq.note[i]) { cv_rect(x + 1, ntop + nh - 2, cw - 2, 2, cur ? C_INK : C_OFF); continue; }
            int32_t y = ntop + nh - 7 - (seq.note[i] - lo) * (nh - 10) / (hi - lo ? hi - lo : 1);
            cv_rect(x + 1, y, cw - 2, 4, cur ? C_INK : C_COMET);
        }
    }
    int32_t ly = 34, lh = 28, W = (int32_t)UI_WIDTH;
    cv_rect(0, ly - 2, W, 1, C_RULE);
    for (uint32_t i = 0; i < LANES; i++) {
        if (lane[i].id == 0xFF) continue;
        const pdef_t *d = &pdef[lane[i].id];
        int32_t span = d->hi - d->lo ? d->hi - d->lo : 1, prev = 0;
        uint16_t c = lane[i].suspended ? C_INK_DIM : lane_colour(lane[i].id);
        for (int32_t x = 0; x < W; x++) {
            uint32_t k = (uint32_t)x * PTS / (uint32_t)W;
            int32_t y = ly + lh - 1 - (lane[i].pt[k] - d->lo) * (lh - 2) / span;
            if (x) cv_line(x - 1, prev, x, y, c);
            prev = y;
        }
    }
    int32_t pos = motion_pos();
    if (pos >= 0 && lanes_used()) cv_rect(pos * W / (int32_t)(PTS * 256u), ly, 1, lh, C_INK);
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_seq_rows(void)
{
    char v[16];
    ui_row(0, "RATE", seq_rate_names[seqset.rate % 3u], C_BRASS);
    fmt(v, seqset.gate, "%");
    ui_row(1, "GATE", v, C_BRASS);
    fmt(v, seq.n, seq.n == 1u ? " STEP" : " STEPS");
    ui_row(2, "LENGTH", seq.n ? v : "2 BARS", C_BRASS);
    ui_row(3, "MOTION", motion_names[seqset.motion % MOTION_SPEEDS], lanes_used() ? C_BRASS : C_OFF);
}

/* --- GLO: the key, its scale on a keyboard (dimmed when the scale is off: every key plays as it is) */
static void draw_glo_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t x = cv_text(0, 0, &UI_LARGE, pc_names[set.key % 12u], C_BRASS, C_BG);
    cv_text(x + 8, 4, &UI_SMALL, set.snap ? scales[scale_now.scale].name : "SCALE OFF: KEYS AS THEY ARE", set.snap ? C_INK : C_OFF, C_BG);
    static const uint8_t white[7] = {0, 2, 4, 5, 7, 9, 11}, black[5] = {1, 3, 6, 8, 10};
    static const uint8_t black_at[5] = {1, 2, 4, 5, 6};
    int32_t ww = 14, y = 26, kh = 34;
    for (uint32_t o = 0; o < 2u; o++)
        for (uint32_t i = 0; i < 7u; i++) {
            int32_t kx = (int32_t)(o * 7u + i) * (ww + 1);
            uint8_t in = !set.snap || scale_contains(white[i]), root = white[i] == set.key % 12u;
            cv_rect(kx, y, ww, kh, root ? C_BRASS : in ? C_INK : C_INK_DIM);
        }
    for (uint32_t o = 0; o < 2u; o++)
        for (uint32_t i = 0; i < 5u; i++) {
            int32_t kx = (int32_t)(o * 7u + black_at[i]) * (ww + 1) - 5;
            uint8_t in = !set.snap || scale_contains(black[i]), root = black[i] == set.key % 12u;
            cv_rect(kx, y, 9, 20, C_BG);
            cv_rect(kx + 1, y, 7, 19, root ? C_BRASS : in ? planet_colour[0] : C_GRAPH);
        }
    if (set.pure) cv_text((int32_t)UI_WIDTH - text_w(&UI_SMALL, "PURE"), 13, &UI_SMALL, "PURE", C_SUN, C_BG);
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_glo_rows(void)
{
    char v[24];
    if (glo_page2) {
        fmt(v, (int32_t)bpm_now(), clk_ext() ? " MIDI" : " BPM");
        ui_row(0, "TEMPO", v, C_INK);
        put_str(put_num(v, set.concert, 1), " CENTS");
        ui_row(1, "CONCERT", set.concert ? v : "A = 440", set.concert ? C_BRASS : C_INK);
        if (set.ch) fmt(v, set.ch, "");
        ui_row(2, "MIDI CH", set.ch ? v : "OMNI", C_INK);
        ui_row(3, "SYNC", set.sync_int ? "INTERNAL" : "AUTO", C_INK);
        return;
    }
    ui_row(0, "KEY", pc_names[set.key % 12u], C_BRASS);
    const char *sn = scales[scale_now.scale].name;
    uint32_t len = 0;
    while (sn[len]) len++;
    ui_row(1, len > 12u ? "" : "SCALE", sn, set.snap ? C_INK : C_INK_DIM);
    ui_row(2, "SCALE", set.snap ? "ON" : "OFF", set.snap ? C_BRASS : C_OFF);
    ui_row(3, "PURE", set.pure ? "ON" : "OFF", set.pure ? C_SUN : C_OFF);
}

/* ------------------------------------------------------------------------------------- knobs and keys */
static int32_t step_clamp(int32_t v, int32_t d, int32_t lo, int32_t hi)
{
    v += d;
    return v < lo ? lo : v > hi ? hi : v;
}

static void param_turn(uint8_t id, int32_t d)   /* a knob on a setting of the sound: the motion lanes hear it */
{
    if (!d || id >= NPARAM) return;
    uint8_t before = pat.v[id];
    pat.v[id] = (uint8_t)step_clamp(before, d * pdef[id].step, pdef[id].lo, pdef[id].hi);
    if (id == PR_SYSTEM && pat.v[id] != before) { system_into(&pat, pat.v[id]); sky_reset = 1; }   /* (a new sky) */
    if (id == PR_LFO_DEPTH && d > 0) pat.v[PR_LFO_ON] = 1;
    motion_touch(id, before);
}

static int8_t knob_param(uint8_t page, uint32_t k)   /* the setting a knob turns on a page (-1: not a sound's) */
{
    switch (page) {
    case P_HOME: return (int8_t)(PR_SYSTEM + k);
    case P_FX: return (int8_t)(PR_SPACE + k);
    case P_EDIT:
        if (sel < NP) { static const uint8_t first[4] = {PR_ORBIT, PR_DIST, PR_MASS, PR_START}; return (int8_t)(first[k] + sel); }
        if (sel == SEL_SUN) { static const uint8_t sun[4] = {PR_SUN_LVL, PR_GLOW, PR_SUN_BRIGHT, PR_SWELL}; return (int8_t)sun[k]; }
        { static const uint8_t comet[4] = {PR_COMET_LVL, PR_GLIDE, PR_TAIL, PR_COMET_BRIGHT}; return (int8_t)comet[k]; }
    case P_ENV: return (int8_t)(PR_ATK + k);
    case P_LFO: return (int8_t)(PR_LFO_TGT + k);
    case P_ARP: return (int8_t)(PR_ARP_PAT + k);
    default: return -1;
    }
}
static uint8_t wave_param(void) { return (uint8_t)(sel < NP ? PR_WAVE + sel : sel == SEL_SUN ? PR_SUN_WAVE : PR_COMET_WAVE); }

static void edit_page(uint8_t page, const int32_t s[4])
{
    for (uint32_t k = 0; k < 4u; k++) {
        if (!s[k]) continue;
        int8_t id = knob_param(page, k);
        if (id >= 0) { param_turn((uint8_t)id, s[k]); continue; }
        if (page == P_SEQ) {
            if (k == 0) seqset.rate = (uint8_t)step_clamp(seqset.rate, s[k], 0, 2);
            if (k == 1) seqset.gate = (uint8_t)step_clamp(seqset.gate, s[k] * 5, 5, 100);
            if (k == 2 && seq.n) seq.n = (uint8_t)step_clamp(seq.n, s[k], 1, SEQ_MAX);
            if (k == 3) seqset.motion = (uint8_t)step_clamp(seqset.motion, s[k], 0, MOTION_SPEEDS - 1);
        } else if (glo_page2) {
            if (k == 0) { set.tempo = (uint8_t)step_clamp(set.tempo, s[k], 40, 240); clk_tempo = set.tempo; }
            if (k == 1) { set.concert = (int8_t)step_clamp(set.concert, s[k], -50, 50); held_publish(); }
            if (k == 2) { set.ch = (uint8_t)step_clamp(set.ch, s[k], 0, 16); midi_ch = set.ch; }
            if (k == 3) { set.sync_int = s[k] > 0; clock_set_sync(set.sync_int); }
        } else {
            if (k == 0) set.key = (uint8_t)((set.key + 120 + s[k]) % 12);
            if (k == 1) set.scale = (uint8_t)(((int32_t)set.scale + (int32_t)SCALE_COUNT * 4 + s[k]) % (int32_t)SCALE_COUNT);
            if (k == 2) set.snap = s[k] > 0;
            if (k == 3) set.pure = s[k] > 0;
            scale_apply();
            held_publish();
        }
    }
}

static uint8_t button_page(uint32_t button)
{
    switch (button) {
    case BTN_HOME: return P_HOME;
    case BTN_FX: return P_FX;
    case BTN_EDIT: return P_EDIT;
    case BTN_ENV: return P_ENV;
    case BTN_LFO: return P_LFO;
    case BTN_ARP: return P_ARP;
    case BTN_SEQ: return P_SEQ;
    case BTN_GLO: return P_GLO;
    default: return 0xFF;
    }
}

static const char *page_title(uint8_t page, char *b)
{
    switch (page) {
    case P_HOME: return "TELLURION";
    case P_FX: return "SPACE";
    case P_EDIT: put_str(put_str(b, "EDIT  "), sel_names[sel % EDIT_PAGES]); return b;
    case P_ENV: return "ENV  PLANETS";
    case P_LFO: return pat.v[PR_LFO_ON] ? "LFO  ON" : "LFO  OFF";
    case P_ARP: return !pat.v[PR_ARP_ON] ? "ARP  OFF" : pat.v[PR_ARP_LATCH] ? "ARP  LATCH" : "ARP  ON";
    case P_SEQ: return rec_on ? "SEQ  REC" : clk_run ? "SEQ  >" : "SEQ";
    default: return glo_page2 ? "GLO  2" : "GLO";
    }
}

static uint16_t title_colour(uint8_t page)
{
    switch (page) {
    case P_HOME: return C_BRASS;
    case P_EDIT: return sel < NP ? planet_colour[sel] : sel == SEL_SUN ? C_SUN : C_COMET;
    case P_SEQ: return rec_on ? C_RED : C_INK;
    default: return C_INK;
    }
}

static void draw_footer(uint8_t page)
{
    switch (page) {
    case P_HOME: ui_footer(sky_on ? "SEL: STOP  HOLD SEL: RESTART" : "SEL: THE SKY TURNS", sky_on ? C_OFF : C_BRASS); break;
    case P_FX: ui_footer("FROM A ROOM TO A CATHEDRAL", C_OFF); break;
    case P_EDIT:
        ui_footer(sel < NP ? "KEYS TUNE IT  ALGORITHM: WAVE" : "ALGORITHM: ITS WAVE", C_OFF);
        break;
    case P_ENV: ui_footer("A PLANET'S NOTE AS IT RINGS", C_OFF); break;
    case P_LFO: ui_footer("LFO: ON / OFF", C_OFF); break;
    case P_ARP: ui_footer(pat.v[PR_ARP_LATCH] ? "HOLD ARP: LATCH OFF" : "ARP: ON/OFF  HOLD: LATCH", C_OFF); break;
    case P_SEQ:
        ui_footer(rec_on ? (clk_run ? "TURN KNOBS: MOTION" : "REC: DONE  SEL: A REST") :
                  seq.n || lanes_used() ? "PLAY, THEN REC: KNOBS" : "REC: RECORD NOTES", rec_on ? C_RED : C_OFF);
        break;
    default: ui_footer(glo_page2 ? "GLO: KEY AND SCALE" : "KEYS: THE KEY  GLO: PAGE 2", C_OFF); break;
    }
}

#define MIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u)
static uint32_t page_state(uint8_t page)
{
    uint32_t h = 2166136261u;
    MIX(sel); MIX(set.key); MIX(set.scale); MIX(set.snap); MIX(set.pure); MIX(set.concert); MIX(set.octave); MIX(sky_on);
    for (uint32_t i = 0; i < NPARAM; i++) MIX(pat.v[i]);
    switch (page) {
    case P_HOME: case P_EDIT:
        for (uint32_t i = 0; i < NP; i++) { MIX(p_ph_pub[i] >> 25); MIX(p_env_pub[i] >> 11); }
        MIX(glow_pub >> 11); MIX(comet_pub >> 5); MIX(fm1_ms - conj_at < 450u);
        break;
    case P_LFO: MIX(lfo_ph_pub >> 25); break;
    case P_ARP: MIX(held_seq); MIX(arp_step_pub); break;
    case P_SEQ:
        MIX(seq.n); MIX(seq_step_pub); MIX(rec_on); for (uint32_t i = 0; i < seq.n; i++) MIX(seq.note[i]);
        MIX(motion_pos() >> 8);
        for (uint32_t i = 0; i < LANES; i++) { MIX(lane[i].id); MIX(lane[i].suspended); if (lane[i].id != 0xFF) for (uint32_t k = 0; k < PTS; k++) MIX(lane[i].pt[k]); }
        break;
    default: break;
    }
    return h;
}

static uint32_t row_state(uint8_t page)
{
    uint32_t h = 2166136261u;
    MIX(glo_page2); MIX(sel); MIX(set.key); MIX(set.concert); MIX(set.pure); MIX(set.scale); MIX(set.snap);
    for (uint32_t i = 0; i < NPARAM; i++) MIX(pat.v[i]);
    if (page == P_SEQ) { MIX(seqset.rate); MIX(seqset.gate); MIX(seq.n); MIX(seqset.motion); MIX(lanes_used()); }
    if (page == P_GLO) { MIX(set.tempo); MIX(set.ch); MIX(set.sync_int); MIX(bpm_now()); MIX(clk_ext()); }
    return h;
}
#undef MIX

static void draw_page(uint8_t page, uint8_t whole)
{
    switch (page) {
    case P_HOME: draw_home_pic(); if (whole) draw_home_rows(); break;
    case P_FX: draw_fx_pic(); if (whole) for (uint32_t k = 0; k < 4u; k++) param_row(k, (uint8_t)(PR_SPACE + k), C_BRASS); break;
    case P_EDIT: draw_edit_pic(); if (whole) draw_edit_rows(); break;
    case P_ENV: draw_env_pic(); if (whole) for (uint32_t k = 0; k < 4u; k++) param_row(k, (uint8_t)(PR_ATK + k), k < 2u ? planet_colour[0] : C_INK); break;
    case P_LFO: draw_lfo_pic(); if (whole) for (uint32_t k = 0; k < 4u; k++) param_row(k, (uint8_t)(PR_LFO_TGT + k), C_INK); break;
    case P_ARP: draw_arp_pic(); if (whole) for (uint32_t k = 0; k < 4u; k++) param_row(k, (uint8_t)(PR_ARP_PAT + k), C_BRASS); break;
    case P_SEQ: draw_seq_pic(); if (whole) draw_seq_rows(); break;
    default: draw_glo_pic(); if (whole) draw_glo_rows(); break;
    }
}

static uint32_t idle_ok;
static void app_idle(void) { if (idle_ok) midi_poll(1); }

/* ----------------------------------------------------------------------------------------------- the loop */
#define NBTN 18u
static void app_main(void)
{
    uint32_t held_since[NBTN] = {0};
    uint32_t long_done = 0, was_on_page = 0;
    uint8_t page = P_HOME, drawn_page = 0xFF;
    uint32_t prev_keys = 0, drawn_state = 0, drawn_rows = 0, drawn_footer = ~0u, title_state = ~0u, drawn_line = ~0u;
    uint32_t strikes_seen[NP] = {0}, note_off_at[NP] = {0}, strike_at = 0;
    uint8_t note_out[NP] = {0};
    static char msg[48];
#if !BOARD_SMK37
    uint8_t battery_drawn = UINT8_MAX;
#endif

    pdef_init();
    if (settings_load(&set, sizeof set) || set.ver != SET_VER) {
        set.ver = SET_VER; set.ch = 0; set.sync_int = 0; set.tempo = 100; set.key = 0; set.scale = SCALE_DEFAULT;
        set.snap = 1; set.pure = 1; set.octave = 0; set.concert = 0;
    }
    if (set.ch > 16u) set.ch = 0;
    if (set.tempo < 40u || set.tempo > 240u) set.tempo = 100;
    if (set.key > 11u) set.key = 0;
    if (set.scale >= SCALE_COUNT) set.scale = SCALE_DEFAULT;
    if (set.octave < -2 || set.octave > 2) set.octave = 0;
    if (set.concert < -50 || set.concert > 50) set.concert = 0;
    set.sync_int &= 1u;
    set.snap &= 1u;
    set.pure &= 1u;
    midi_ch = set.ch;
    clk_tempo = set.tempo;
    clock_set_sync(set.sync_int);
    scale_apply();
    presets_init();
    preset_load(0);
    sound_publish();
    sky_on = 0;                                 /* (at power-on the sky stands still, and silent: SEL starts it) */
    for (uint32_t i = 0; i < NP; i++) strikes_seen[i] = p_strikes[i];

    draw_boot_logo();
    uint32_t boot_started = fm1_ms;
    for (;;) {
        if (mirror_poll()) drawn_page = 0xFF;
        if (backup_poll()) { platform_poll(); continue; }
        platform_poll();
        clock_poll();
        uint32_t now = fm1_ms, rel;
        uint32_t b = fm1_input_edges(&rel);
        uint32_t held_b = fm1_in.buttons;

        /* ---- buttons: pages on press; holds; taps on release */
        for (uint32_t i = 0; i < NBTN; i++) {
            uint32_t bit = 1u << i;
            if (b & bit) {
                held_since[i] = now;
                long_done &= ~bit;
                uint8_t to = button_page(i);
                if (to != 0xFF) {
                    if (page == to) was_on_page |= bit; else was_on_page &= ~bit;
                    page = to;
                }
                if (i == BTN_OCT_DOWN || i == BTN_OCT_UP) {
                    set.octave = (int8_t)step_clamp(set.octave, i == BTN_OCT_UP ? 1 : -1, -2, 2);
                    char *p = put_str(msg, "KEYS: OCTAVE ");
                    if (set.octave) put_num(p, set.octave, 1); else put_str(p, "0");
                    say(msg);
                }
            }
            if ((held_b & bit) && !(long_done & bit) && now - held_since[i] >= LONG_MS && !(b & bit)) {
                if (i == BTN_SEQ && page == P_SEQ) { long_done |= bit; seq.n = 0; say("SEQ NOTES CLEARED"); }
                if (i == BTN_REC) { long_done |= bit; motion_clear(); say("MOTION CLEARED"); }
                if (i == BTN_ARP) {
                    long_done |= bit;
                    pat.v[PR_ARP_LATCH] = !pat.v[PR_ARP_LATCH];
                    if (pat.v[PR_ARP_LATCH]) { pat.v[PR_ARP_ON] = 1; say("ARP LATCH: LET GO, IT PLAYS ON"); }
                    else { arp_unlatch(); say("ARP LATCH OFF"); }
                }
                if (i == BTN_SEL && !(rec_on && !clk_run)) {
                    long_done |= bit;
                    sky_reset = 1;
                    if (!sky_on) sky_on = 1;
                    say("EVERY PLANET BACK TO ITS START");
                }
            }
            if ((rel & bit) && !(long_done & bit)) {
                if (i == BTN_EDIT && (was_on_page & bit)) sel = (uint8_t)((sel + 1u) % EDIT_PAGES);
                if (i == BTN_GLO && (was_on_page & bit)) glo_page2 = !glo_page2;
                if (i == BTN_LFO && (was_on_page & bit)) { pat.v[PR_LFO_ON] = !pat.v[PR_LFO_ON]; say(pat.v[PR_LFO_ON] ? "LFO ON" : "LFO OFF"); }
                if (i == BTN_ARP && (was_on_page & bit)) {
                    all_off();
                    pat.v[PR_ARP_ON] = !pat.v[PR_ARP_ON];
                    say(pat.v[PR_ARP_ON] ? "ARP ON" : "ARP OFF");
                }
                if (i == BTN_PLAY) clock_toggle();
                if (i == BTN_REC) {
                    rec_on = !rec_on;
                    rec_fresh = rec_on && !clk_run;
                    if (rec_on) page = P_SEQ;
                    say(rec_on ? (clk_run ? "REC: TURN KNOBS, PLAY KEYS" : "REC: PLAY THE NOTES") : "RECORDED");
                }
                if (i == BTN_SEL) {
                    if (rec_on && !clk_run) { seq_record(0); say("A REST"); }
                    else sky_set(!sky_on);
                }
            }
        }
        if (b & (1u << BTN_SAVE)) {             /* SAVE: the sound into a USER slot, and the settings */
            uint8_t slot = preset >= FACTORY ? preset : last_user;
            store.user[slot - FACTORY] = pat;
            store.magic = PRESET_MAGIC;
            note_send(2, 0, 0, 0);
            int ok = blob_save(PRESET_BLOB, &store, sizeof store) >= 0;
            settings_save(&set, sizeof set);
            preset = last_user = slot;
            char *p = put_str(msg, ok ? "SAVED TO " : "COULD NOT SAVE ");
            preset_name(slot, p);
            say(msg);
        }

        /* ---- encoders: SELECT the EDIT page; ALGORITHM its wave; PRESETS a sound */
        int32_t e = fm1_enc_take(ENC_SELECT);
        if (e) {
            sel = (uint8_t)step_clamp(sel, e, 0, EDIT_PAGES - 1);
            page = P_EDIT;
            say(sel_names[sel]);
        }
        e = fm1_enc_take(ENC_ALGORITHM);
        if (e) {
            uint8_t id = wave_param();
            param_turn(id, e);
            put_str(put_str(put_str(msg, sel_names[sel % EDIT_PAGES]), ": "), wave_names[pat.v[id] % WAVES]);
            say(msg);
        }
        e = fm1_enc_take(ENC_PRESETS);
        if (e) {
            all_off();
            preset_load((uint8_t)step_clamp(preset, e, 0, FACTORY + USERS - 1));
            preset_name(preset, msg);
            say(msg);
        }
        int32_t steps[4];
        for (uint32_t k = 0; k < 4; k++) steps[k] = fm1_enc_take(ENC_KNOB1 + k);
        if (steps[0] || steps[1] || steps[2] || steps[3]) edit_page(page, steps);

        /* ---- the keys: the comet (a PLANET page: that planet's note; GLO: the key) */
        uint32_t keys = fm1_in.notes, down = keys & ~prev_keys, up = prev_keys & ~keys;
        prev_keys = keys;
        for (uint32_t k = 0; k < 27u; k++) {
            int32_t note = lowest_note() + (int32_t)k;
            if (up >> k & 1u) play(0, (uint8_t)note);
            if (down >> k & 1u) {
                if (page == P_GLO) { glo_key((uint8_t)note); say(say_glo_key()); }
                else if (page == P_EDIT && sel < NP) {
                    tune_planet(sel, (uint8_t)note);
                    char *p = put_str(put_str(msg, sel_names[sel]), ": ");
                    put_note(p, ring_pitch(pat.v[PR_DIST + sel]));
                    say(msg);
                } else play(1, (uint8_t)note);
            }
        }

        midi_poll(0);
        motion_poll(now);
        sound_publish();
        if (message && now - message_at > 1500u) message = 0;

        /* ---- the planets out over MIDI, as they ring (a short note each) */
        uint32_t ch_out = midi_out_ch();
        for (uint32_t i = 0; i < NP; i++) {
            uint32_t s = p_strikes[i];
            if (s != strikes_seen[i]) {
                strikes_seen[i] = s;
                strike_at = now;
                if (note_out[i]) midi_send(0x80u | ch_out, note_out[i], 0);
                note_out[i] = (uint8_t)clampi((p_pitch[i] + 128) >> 8, 1, 127);
                midi_send(0x90u | ch_out, note_out[i], 90u);
                note_off_at[i] = now + 150u;
            }
            if (note_out[i] && (int32_t)(now - note_off_at[i]) >= 0) { midi_send(0x80u | ch_out, note_out[i], 0); note_out[i] = 0; }
        }
        if (conj_count != conj_seen) { conj_seen = conj_count; conj_at = now; conj_mask_now = conj_mask_pub; }

        /* ---- LEDs: the keys held lit; the scale's notes glow. SEL: lit while the sky turns, a wink as a planet rings */
        for (uint32_t k = 0; k < 27u; k++) {
            int32_t n = lowest_note() + (int32_t)k, pc = (n + 1200) % 12;
            fm1_led_key(KEY_LED(k), keys >> k & 1u);
            fm1_led_key_glow(KEY_LED(k), set.snap ? scale_contains((uint8_t)pc) : pc == set.key % 12u);
        }
        static uint32_t beat_seen, beat_t;
        if (clk_ui_beat != beat_seen) { beat_seen = clk_ui_beat; beat_t = now; }
        fm1_led_key(BTN_FX, page == P_FX);
        fm1_led_key_glow(BTN_FX, pat.v[PR_REVERB] || pat.v[PR_ECHO]);
        fm1_led_key(BTN_SEL, sky_on && now - strike_at > 70u);
        fm1_led_key_glow(BTN_SEL, sky_on);
        fm1_led_key(BTN_OCT_UP, set.octave > 0);
        fm1_led_key(BTN_OCT_DOWN, set.octave < 0);
        fm1_led_key(BTN_PLAY, clk_run && now - beat_t > 90u);
        fm1_led_key(BTN_REC, rec_on && (now / 300u) % 2u == 0);
        fm1_led_key_glow(BTN_REC, lanes_used() != 0);
        fm1_led_key(BTN_HOME, page == P_HOME || lim_pub < 26000);
        fm1_led_key(BTN_SEQ, page == P_SEQ);
        fm1_led_key_glow(BTN_SEQ, seq.n != 0);
        fm1_led_key(BTN_EDIT, page == P_EDIT);
        fm1_led_key(BTN_ENV, page == P_ENV);
        fm1_led_key(BTN_LFO, page == P_LFO);
        fm1_led_key_glow(BTN_LFO, pat.v[PR_LFO_ON] && pat.v[PR_LFO_DEPTH]);
        fm1_led_key(BTN_ARP, page == P_ARP);
        fm1_led_key_glow(BTN_ARP, pat.v[PR_ARP_ON]);
        fm1_led_key(BTN_GLO, page == P_GLO);
        fm1_led_key(BTN_SAVE, message && message == msg && now - message_at < 1500u && preset >= FACTORY);

        /* ---- the screen */
        if (drawn_page == 0xFF && now - boot_started < BOOT_LOGO_MS && !b && !keys) continue;
        idle_ok = 1;
        uint8_t whole = page != drawn_page;
        if (whole) {
            lcd_fill(0, 0, 240, 240, C_BG);
            ui_divider(40, C_RULE);
            ui_divider(211, C_RULE);
            drawn_page = page;
            drawn_footer = drawn_line = title_state = ~0u;
#if !BOARD_SMK37
            battery_drawn = UINT8_MAX - 1u;
#endif
        }
        char tb[32];
        const char *title = page_title(page, tb);
        uint32_t ts = 2166136261u;
        for (const char *c = title; *c; c++) ts = (ts ^ (uint8_t)*c) * 16777619u;
        ts ^= (uint32_t)page << 24 ^ (uint32_t)title_colour(page) * 31u;
        if (ts != title_state) {
            lcd_fill(UI_LEFT, 10, UI_WIDTH - UI_BATTERY_WIDTH - 4u, 26, C_BG);
            ui_text(UI_LEFT, 13, UI_WIDTH - UI_BATTERY_WIDTH - 8u, &UI_LARGE, title, title_colour(page), 0);
            title_state = ts;
        }
        uint32_t ls = (uint32_t)(out_lev_pub >> 9) ^ (uint32_t)preset << 12 ^ (uint32_t)pat.v[PR_SYSTEM] << 17 ^
                      (uint32_t)sky_on << 21 ^ (uint32_t)(lim_pub < 24000) << 22 ^ (uint32_t)system_kept() << 23 ^
                      (uint32_t)page << 26 ^ (p_ph_pub[0] >> 27) * 2654435761u;
        if (ls != drawn_line) { draw_sound_line(); drawn_line = ls; }
        uint32_t ps = page_state(page), rs = row_state(page);
        if (whole || ps != drawn_state || rs != drawn_rows) {
            draw_page(page, whole || rs != drawn_rows);
            drawn_state = ps;
            drawn_rows = rs;
        }
        uint32_t fs = (uint32_t)(uintptr_t)message ^ message_at * 31u ^ (uint32_t)page << 3 ^ (uint32_t)pat.v[PR_ARP_ON] << 9 ^
                      (uint32_t)rec_on << 10 ^ (uint32_t)sel << 11 ^ (uint32_t)glo_page2 << 14 ^ (uint32_t)sky_on << 15 ^
                      (uint32_t)clk_run << 16 ^ (uint32_t)(seq.n != 0) << 17 ^ lanes_used() << 18 ^ (uint32_t)pat.v[PR_ARP_LATCH] << 21;
        if (fs != drawn_footer) {
            if (message) ui_footer(message, C_INK); else draw_footer(page);
            drawn_footer = fs;
        }
#if !BOARD_SMK37
        uint8_t battery_level = read_battery_level(now);
        if (battery_drawn != battery_level) { draw_battery(battery_level); battery_drawn = battery_level; }
#endif
        idle_ok = 0;
    }
}
