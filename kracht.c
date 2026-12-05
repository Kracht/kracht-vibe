/* SPDX-License-Identifier: GPL-3.0-or-later
 * KRACHT – hard techno drums for VIBE FM.
 *
 *   KICK    a kick designer, rendered offline at x4 (no aliasing however hard it is driven); presets EXHALE,
 *           KRACHT, PSY, HOUSE, RUMBLE, ZAP, INDUSTRIAL
 *   RUMBLE  the kick into a long dark hall, cut to the bottom octave, saturated, and ducked by the kick itself –
 *           sample-exact. The hall is a convolution baked per kick (FFT), so a hit plays a ready rumble one-shot and
 *           only the saturation, the low-pass and the duck run live
 *   DRUMS   closed and open hat, clap: synthesised voices
 *   SEQ     16 steps per lane, a pattern book, swing; the DAW's song position when it plays, else its own tempo
 *   SIDE    the VIBE touch: IN 1 + 2 run through and are ducked by the kick – put it on a bass or a pad track as a
 *           sidechain; the kick also fires GATE OUT
 *
 *   PERFORM SHIFT + a pad: 16 FX on the drums while it is held (repeat, tape stop, pitch, reverse, filters, delay and
 *           hall throws, crush, no kick) · LEFT: note repeat on the keys · REC: overdub the keys and MIDI into the
 *           steps · SHIFT + a key: the kick tuned to that note · RIGHT: a fill · SHIFT + K1-K6: six scenes ·
 *           quantize for what is played by hand, and a length per lane (polymeter) – SHIFT on the SEQ page
 *   STATE   everything is kept in state.bin – the values, the steps, mutes, preset and the six scenes: written when the
 *           host saves (the DAW's project) and 1.5 s after the last change, read at the start
 *   MIDI    notes in (the keys, USB/DIN MIDI, the DAW) by a map – KRACHT, GM, MPC or learned; the sequencer's notes
 *           out to a DAW track or an MPC (sample-exact), and the clock with START / STOP when KRACHT leads
 *
 * Pages (K keys): K1 KICK · K2 PUNCH · K3 DRUMS · K4 SIDE · K5 RUMBLE · K6 SEQ (again: MIDI). Pads = the 16 steps of
 * the lane chosen with F1-F4 or A (KICK HAT OPEN CLAP), F5 or DATA = the lane's pattern from the book, on the next bar (F5 held
 * 1 s: the lane empty), B = kick preset (F6 / + next, - previous; + and - are VB_OCT_UP / VB_OCT_DOWN in the play row) – A the
 * track, B the sound, DATA the pattern, as the SDK's UI guide has it. PLAY / STOP.
 *
 * Without pads and keys (a VIBE Box): K6 = TRACKS first (again: SEQ, MIDI), the steps under the encoders – A the step, B the lane's
 * value, 1-4 the four lanes on that step, DATA pressed = on / off; the FX: SHIFT + A picks one, SHIFT + B its amount,
 * SHIFT + + (or RIGHT, from a controller) held plays it (twice: latched), SHIFT + - is the fill; SHIFT + RETURN makes K1-K6 drum keys (KICK HAT OPEN CLAP, a kick accent,
 * a ghost hat) and back, - / + then repeat and fill. FOCUS: ENTER or DATA held 0.6 s.
 * Touch (the VIBE Box's screen, the player, the plugin): a step tapped = as its pad, a lane's name = the lane, a page's
 * name at the top = its K key; a drag in a value's column turns that encoder (the host's house layout).
 * (SDK: HARDWARE.md).
 */
#include "vibe.h"
#include "vibe_dsp.h"
#include "vibe_gfx.h"
#include "kick.h"

void *memset(void *d, int c, size_t n);

VIBE_PARALLEL_AUDIO

/* ---- parameters: the kick's thirty, then the instrument's -------------------------------------------------------- */
enum { P_RLEVEL = K_COUNT, P_RTONE, P_RDRIVE, P_DUCK, P_RELEASE,
       P_HDEC, P_HTONE, P_ODEC, P_CDEC, P_INGAIN, P_SCDEPTH, P_MDRIVE, P_VOLUME,
       P_TEMPO, P_SWING, P_LV0, P_LV1, P_LV2, P_LV3,
       P_MMAP, P_MINCH, P_MOUTCH, P_MOUT, P_LN0, P_LN1, P_LN2, P_LN3, P_NRATE,
       P_QUANT, P_QSTR, P_LEN0, P_LEN1, P_LEN2, P_LEN3, P_COUNT };
static const char *const PRESET_NAMES[NKP] = { "EXHALE", "KRACHT", "PSY", "HOUSE", "RUMBLE", "ZAP", "INDUSTRIAL" };
static vibe_param PARAMS[P_COUNT];
static const char *const MAP_NAMES[4] = { "KRACHT", "GM", "MPC", "LEARN" };
static const char *const IN_CH[17] = { "OMNI", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16" };
static const char *const NR_NAMES[6] = { "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T" };
static const float NR_BEATS[6] = { 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f };
static const char *const Q_NAMES[4] = { "OFF", "1/16", "1/8", "1/4" };
static const char *const MOUT_NAMES[4] = { "OFF", "NOTES", "CLOCK", "BOTH" };   /* bit 0 notes, bit 1 clock */
static const vibe_param MORE[P_COUNT - K_COUNT] = {
  { "rumble",   "Rumble",     0, 1, 0.6f,  "", 0, 0 },
  { "r_tone",   "R tone",     0, 1, 0.3f,  "", 0, 0 },
  { "r_drive",  "R drive",    0, 1, 0.55f, "", 0, 0 },
  { "duck",     "Duck",       0, 1, 0.85f, "", 0, 0 },
  { "release",  "Release",    0.1f, 1, 0.5f, "beats", 0, 0 },
  { "h_decay",  "Hat decay",  12, 700, 42, "ms", 0, 0 },
  { "h_tone",   "Hat tone",   0, 1, 0.5f,  "", 0, 0 },
  { "o_decay",  "Open decay", 40, 900, 230, "ms", 0, 0 },
  { "c_decay",  "Clap decay", 40, 700, 190, "ms", 0, 0 },
  { "in_gain",  "Input",      0, 1, 0.0f,  "", 0, 0 },
  { "sc_depth", "Sidechain",  0, 1, 0.8f,  "", 0, 0 },
  { "m_drive",  "Glue",       0, 1, 0.25f, "", 0, 0 },
  { "volume",   "Volume",     0, 1, 0.85f, "", 0, 0 },
  { "tempo",    "Tempo",      120, 170, 150, "bpm", 0, 0 },
  { "swing",    "Swing",      0, 0.5f, 0,  "", 0, 0 },
  { "lv_kick",  "Kick",       0, 1, 0.85f, "", 0, 0 },
  { "lv_hat",   "Hat",        0, 1, 0.6f,  "", 0, 0 },
  { "lv_open",  "Open",       0, 1, 0.5f,  "", 0, 0 },
  { "lv_clap",  "Clap",       0, 1, 0.6f,  "", 0, 0 },
  { "midi_map", "Map",        0, 3, 0,     "", 4, MAP_NAMES },
  { "midi_in",  "In ch",      0, 16, 0,    "", 17, IN_CH },
  { "midi_och", "Out ch",     0, 15, 9,    "", 16, IN_CH + 1 },
  { "midi_out", "Out",        0, 3, 0,     "", 4, MOUT_NAMES },
  { "learn_kick", "Learn kick", 0, 127, 36, "", 128, 0 },
  { "learn_hat",  "Learn hat",  0, 127, 42, "", 128, 0 },
  { "learn_open", "Learn open", 0, 127, 46, "", 128, 0 },
  { "learn_clap", "Learn clap", 0, 127, 39, "", 128, 0 },
  { "nr_rate",  "Repeat",     0, 5, 2,     "", 6, NR_NAMES },
  { "quantize", "Quantize",   0, 3, 0,     "", 4, Q_NAMES },
  { "q_strength", "Q strength", 50, 100, 100, "%", 0, 0 },
  { "len_kick", "Length",     0, 15, 15,   "", 16, IN_CH + 1 },     /* steps - 1 */
  { "len_hat",  "Length",     0, 15, 15,   "", 16, IN_CH + 1 },
  { "len_open", "Length",     0, 15, 15,   "", 16, IN_CH + 1 },
  { "len_clap", "Length",     0, 15, 15,   "", 16, IN_CH + 1 },
};
static const char *GROUPS[P_COUNT];
static float kp[K_COUNT];                     /* the kick's values as the control flow renders them */
static float P(int i) { return vibe_param_get(i); }
static int PI_(int i) { return (int)(vibe_param_get(i) + 0.5f); }

/* ---- the pattern book ----------------------------------------------------------------------------------------- */
#define LANES 4
enum { L_KICK, L_HAT, L_OPEN, L_CLAP };
static const char *const LANE_NAME[LANES] = { "KICK", "HAT", "OPEN", "CLAP" };

/* ---- the MIDI maps: which note plays a lane, which note a lane sends ------------------------------------------
   KRACHT  in: by pitch class, any octave (C kick, D/E clap, F#/G# hat, A# open, the rest kick) · out: C1 D1 F#1 A#1
   GM      in: 35/36 kick, 37-40 clap, 42/44 hat, 46 open · out: 36 39 42 46
   MPC     pads A01-A04 in the chromatic layout: 36 kick, 37 clap, 38 hat, 39 open – in and out
   LEARN   one note a lane (learn_*), in and out. The VIBE's own keys always play by pitch class. */
enum { MAP_KRACHT, MAP_GM, MAP_MPC, MAP_LEARN };
static const uint8_t MAP_OUT[3][LANES] = { { 36, 42, 46, 38 }, { 36, 42, 46, 39 }, { 36, 38, 39, 37 } };
static int key_lane(int note)
{
  int pc = note % 12;
  return pc == 2 || pc == 3 || pc == 4 ? L_CLAP : pc == 6 || pc == 8 ? L_HAT : pc == 10 ? L_OPEN : L_KICK;
}
static int out_note(int map, int l, const float *learned) { return map == MAP_LEARN ? (int)(learned[l] + 0.5f) : MAP_OUT[map][l]; }
static int in_lane(int map, int note, const float *learned)
{
  switch (map) {
  case MAP_KRACHT: return key_lane(note);
  case MAP_GM: return note == 35 || note == 36 ? L_KICK : note >= 37 && note <= 40 ? L_CLAP : note == 42 || note == 44 ? L_HAT : note == 46 ? L_OPEN : -1;
  case MAP_MPC: { static const int8_t L[4] = { L_KICK, L_CLAP, L_HAT, L_OPEN }; return note >= 36 && note <= 39 ? L[note - 36] : -1; }
  default: for (int l = 0; l < LANES; l++) if ((int)(learned[l] + 0.5f) == note) return l; return -1;
  }
}
typedef struct { const char *name, *s; } book_t;
static const book_t BOOK_KICK[] = { { "four", "X...X...X...X..." }, { "four, pickup", "X...X...X...X.o." },
  { "rolling", "X..oX...X..oX..." }, { "gallop", "X..xX...X..xX..x" }, { "double end", "X...X...X...X.x." },
  { "broken", "X...X...X..xX..." }, { "half", "X.......X......." }, { "out", "................" } };
static const book_t BOOK_HAT[] = { { "offbeat", "..x...x...x...x." }, { "sixteenths", "oxXxoxXxoxXxoxXx" },
  { "eighths", "x.x.x.x.x.x.x.x." }, { "offbeat + ghost", "..x.o.x...x.o.x." }, { "gallop", "..xo..xo..xo..xo" },
  { "rolling", "o.x.oox.o.x.oox." }, { "drive", "xxXxxxXxxxXxxxXx" }, { "out", "................" } };
static const book_t BOOK_OPEN[] = { { "offbeat", "..x...x...x...x." }, { "offbeat accent", "..X...X...X...Xo" },
  { "every other", "..x.......x....." }, { "bar end", "..............x." }, { "offbeat + 16th", "..x..ox...x..ox." },
  { "ghost run", "..x.o.x.o.x.o.x." }, { "out", "................" } };
static const book_t BOOK_CLAP[] = { { "two & four", "....X.......X..." }, { "two & four, ghost", "....X.......X..o" },
  { "push", "....X..o....X..." }, { "double end", "....X.......X.X." }, { "industrial", "..x...x...x...x." },
  { "four only", "............X..." }, { "every beat", "X...X...X...X..." }, { "out", "................" } };
static const book_t *const BOOK[LANES] = { BOOK_KICK, BOOK_HAT, BOOK_OPEN, BOOK_CLAP };
static const int BOOK_N[LANES] = { 8, 8, 7, 8 };
static volatile float pat[LANES][16];         /* control writes (pads), audio reads – and writes a queued change */
static int book_at[LANES];
static float book_val[LANES][8][16];          /* the book as step values, for the audio flow */
static float step_val(char c) { return c == 'X' ? 1.0f : c == 'x' ? 0.8f : c == 'o' ? 0.42f : c == '?' ? -0.7f : 0.0f; }   /* <0: 50 % */
static void load_pattern(int lane, int i)
{
  for (int k = 0; k < 16; k++) pat[lane][k] = step_val(BOOK[lane][i].s[k]);
  book_at[lane] = i;
}
/* live: a pattern change (F5) and a mute (SHIFT + F1-F4) wait for the next bar's first step; the audio flow applies
   them there, to the sample. Stopped, they apply at once. */
static volatile int32_t q_seq[LANES], q_idx[LANES], q_done[LANES];   /* control: idx then seq; audio: done = seq */
static volatile int32_t mute_req[LANES], mute_act[LANES];

/* ---- performance (control writes, audio reads) ---------------------------------------------------------------
   FX: SHIFT + a pad, as long as the pad is held (tapped twice quickly: latched until tapped again). On the drums –
   kick, rumble, hats, clap – never on IN 1+2, so whatever runs through the sidechain keeps pumping.
     row 1  REPEAT 1 · 1/2 · 1/4 · 1/8 beat           row 2  TAPE STOP · PITCH DOWN · PITCH UP · REVERSE
     row 3  LP SWEEP · HP SWEEP · TELEPHONE · WASH     row 4  DELAY · HALL · CRUSH · NO KICK
   Rows 1-2 play from a ring of the drums, one at a time (the newest held), and start and end on a 16th. The pad's
   velocity is the amount. */
enum { FX_R1, FX_R2, FX_R4, FX_R8, FX_TAPE, FX_PDOWN, FX_PUP, FX_REV, FX_LP, FX_HP, FX_BP, FX_WASH,
       FX_DLY, FX_HALL, FX_CRUSH, FX_NOKICK, FX_N };
static const char *const FX_NAME[FX_N] = { "REPEAT 1", "REPEAT 1/2", "REPEAT 1/4", "REPEAT 1/8", "TAPE STOP", "PITCH DOWN",
  "PITCH UP", "REVERSE", "LP SWEEP", "HP SWEEP", "TELEPHONE", "WASH", "DELAY", "HALL", "CRUSH", "NO KICK" };
static volatile int32_t fx_on[FX_N];
static volatile uint32_t fx_seq[FX_N];        /* press order: the newest ring FX / filter wins */
static volatile float fx_vel[FX_N];
/* note repeat: the VIBE's keys held per lane, while LEFT is on; REC: hits from the keys and MIDI land in the steps */
static volatile int32_t nr_on, nr_held[LANES], rec_on;
static volatile float nr_vel[LANES];
/* fill (RIGHT): held = a fill while held, tapped = a fill on the next half bar that leads into a bar */
static volatile int32_t fill_hold, fill_tap, fill_on_pub;
/* scenes (SHIFT + K1-K6): patterns, mutes and lengths switch on the next bar in the audio flow (control writes the
   scene's steps in scn_pat, then the request), the sound (preset, kick and drum values) right after, from control */
#define SCENES 6
static volatile float scn_pat[LANES][16];
static volatile int32_t scn_mute[LANES], scn_len[LANES], scn_seq, scn_done;

/* ---- the rumble's hall: an FFT convolution per kick ------------------------------------------------------------ */
#define FFT_MAX_LOG 19
#define FFT_MAX (1 << FFT_MAX_LOG)
#define SLOTS 3
static float re[FFT_MAX], im[FFT_MAX], Hre[FFT_MAX], Him[FFT_MAX];
static float tw_c[FFT_MAX / 2], tw_s[FFT_MAX / 2];
static float kick_buf[SLOTS][KICK_MAX];
static float rmb_L[SLOTS][FFT_MAX], rmb_R[SLOTS][FFT_MAX];
static int kick_len_c[SLOTS], rmb_len_c[SLOTS];   /* control's copy */
static volatile int32_t kick_len_pub[SLOTS], rmb_len_pub[SLOTS];
static int H_len, ir_len;
static float SR;

/* The FFT, the hall and the rumble as one job in portions (rj_step does about `budget` butterflies' worth of work,
   returns 1 when the rumble is in its slot) – for the same reason as the kick's: one thread for audio and control. */
typedef struct { uint32_t M, i, j, len, s, k; int inv, bitrev, done; } fft_job;
static void fft_begin(fft_job *f, uint32_t M, int inverse) { f->M = M; f->inv = inverse; f->i = 1; f->j = 0; f->bitrev = 1; f->len = 2; f->s = 0; f->k = 0; f->done = 0; }
static int fft_step(fft_job *f, long *budget)
{
  uint32_t M = f->M;
  if (f->bitrev) {
    for (; f->i < M && *budget > 0; f->i++, (*budget)--) {
      uint32_t i = f->i, j = f->j, bit = M >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit; f->j = j;
      if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    if (f->i < M) return 0;
    f->bitrev = 0;
  }
  float sg = f->inv ? 1.0f : -1.0f;
  for (; f->len <= M; f->len <<= 1, f->s = 0, f->k = 0) {
    uint32_t len = f->len, half_ = len >> 1, step = FFT_MAX / len;
    for (; f->s < M; f->s += len, f->k = 0) {
      for (; f->k < half_; f->k++) {
        if (*budget <= 0) return 0;
        (*budget)--;
        uint32_t k = f->k, a = f->s + k, b = a + half_;
        float c = tw_c[k * step], sn = sg * tw_s[k * step];
        float xr = re[b] * c - im[b] * sn, xi = re[b] * sn + im[b] * c;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr;        im[a] += xi;
      }
    }
  }
  f->done = 1;
  return 1;
}

/* the hall's impulse (2.6 s, noise darkened at 900 Hz, (1 - t)^1.6), with the rumble's fixed filters baked in
   (low-pass 320 Hz, high-pass 32 Hz: linear, so they belong to the impulse), left in re, right in im, then H = FFT */
typedef struct {
  int phase, slot, n, need, L, len, c, i;
  uint32_t seed, ver;
  double k, y; dbq lp, hp;
  float peak, bpm, duck, rel, tone;
  double rc, rs;                                               /* the hall's turn: cos, sin */
  const float *kick;
  fft_job f;
} rumble_job;
static rumble_job RJ;
static float bake_bpm(void);

static void rj_begin(int slot, const float *kick, int n, uint32_t ver)
{
  rumble_job *r = &RJ;
  r->slot = slot; r->kick = kick; r->ver = ver; r->bpm = bake_bpm(); r->duck = P(P_DUCK); r->rel = P(P_RELEASE); r->tone = P(P_RTONE);
  r->need = n + (int)(2.6f * SR); r->L = 1 << 12;
  while (r->L < r->need && r->L < FFT_MAX) r->L <<= 1;
  if (n > r->L - (int)(2.6f * SR)) n = r->L - (int)(2.6f * SR);
  r->n = n;
  r->i = 0; r->c = 0;
  if (r->L != H_len) {                                           /* a new length: the hall first */
    ir_len = (int)(2.6f * SR);
    r->k = d_exp(-D_TAU * 900.0 / SR); r->seed = 0x68616c6c; r->y = 0;
    dbq_set(&r->lp, BQ_LP, 320, SR, 0.7, 0); dbq_set(&r->hp, BQ_HP, 32, SR, 0.7, 0);
    r->phase = 1;
  } else r->phase = 4;
}

/* The rumble against its own kick. Hits on the beat make kick and rumble trains that only live on the beat's harmonics
   (m · bpm/60 Hz): there the kick is K_m and the rumble K_m · H_m (H: the hall), and the duck multiplies the rumble by a
   gain that repeats every beat (coefficients G_j). A noise hall's phase on those harmonics is chance – on EXHALE's 47 Hz at
   150 bpm the rumble stood against the kick and took bass away. So the hall is turned by the one angle that makes the
   cross term of kick and ducked rumble (below 200 Hz) largest: sum over m of conj(K_m) · (G * R')_m, R' = R turned. */
#define TURN_M 96
#define TURN_J 24
static void rj_turn(rumble_job *r)
{
  int L = r->L;
  double T = 60.0 / (r->bpm > 1.0f ? r->bpm : 150.0f), fh = 1.0 / T;
  int M = (int)(200.0 / fh); if (M > TURN_M) M = TURN_M;
  static double Kr[TURN_M + 1], Ki[TURN_M + 1], Rr[TURN_M + 1], Ri[TURN_M + 1];
  for (int m = 0; m <= M; m++) {
    int k = (int)(m * fh * L / SR + 0.5);
    Kr[m] = Ki[m] = Rr[m] = Ri[m] = 0;
    if (m == 0 || k >= L / 2) continue;
    double kr = re[k], ki = im[k];                                  /* the kick (whole): a real signal, re/im is its spectrum */
    double hr = Hre[k], hi = Him[k], gr = Hre[L - k], gi = -Him[L - k];   /* H(k) and conj(H(L-k)) */
    double mr = ((hr + gr) + (hi - gi)) * 0.25, mi = ((hi + gi) - (hr - gr)) * 0.25;   /* (left + right) / 2 */
    /* and the two live low-passes at TONE (70 + 220 · tone Hz, Q 0.6, as bq_set): they turn the phase there by tens of degrees */
    double w = D_TAU * m * fh / SR, cw = d_cos(w);
    double wc = D_TAU * (70.0 + 220.0 * r->tone) / SR, c = d_cos(wc), sa = d_sin(wc) / 1.2, b0 = (1 - c) / 2 / (1 + sa), b1 = 2 * b0;
    double a1 = -2 * c / (1 + sa), a2 = (1 - sa) / (1 + sa);
    double z1r = cw, z1i = -d_sin(w), z2r = cw * cw - z1i * z1i, z2i = 2 * cw * z1i;   /* e^-iw, e^-2iw */
    double nr = b0 + b1 * z1r + b0 * z2r, ni = b1 * z1i + b0 * z2i, dr = 1 + a1 * z1r + a2 * z2r, di = a1 * z1i + a2 * z2i;
    double dd = dr * dr + di * di, fr = (nr * dr + ni * di) / dd, fi = (ni * dr - nr * di) / dd;
    double f2r = fr * fr - fi * fi, f2i = 2 * fr * fi;                 /* both low-passes */
    double hr2 = mr * f2r - mi * f2i, hi2 = mr * f2i + mi * f2r;
    Rr[m] = kr * hr2 - ki * hi2; Ri[m] = kr * hi2 + ki * hr2;         /* the rumble: made from the whole kick, never choked */
  }
  /* the kick as it plays: the next hit chokes it, so only one beat of it counts (decimated by 8: the harmonics are low) */
  int nb = (int)(T * SR); if (nb > r->n) nb = r->n;
  for (int m = 1; m <= M; m++) {
    double w = D_TAU * m * fh * 8.0 / SR, cw = d_cos(w), sw = d_sin(w), pr = 1, pi = 0, sr = 0, si = 0;
    for (int i = 0; i + 8 <= nb; i += 8) {
      const float *x = r->kick + i;
      double v = (x[0] + x[1] + x[2] + x[3] + x[4] + x[5] + x[6] + x[7]) * 0.125;
      sr += v * pr; si -= v * pi;                                   /* sum x e^(-i w n) */
      double t = pr * cw - pi * sw; pi = pr * sw + pi * cw; pr = t;
    }
    Kr[m] = sr; Ki[m] = si;
  }
  /* the duck over one beat: g(t) = 1 - D e^(-a t), a from RELEASE (-40 dB at the release time) */
  double D = r->duck, rel = r->rel * T; if (rel < 64.0 / SR) rel = 64.0 / SR;
  double a = 4.6 / rel, e = (1.0 - d_exp(-a * T)) / T;
  double Gr[2 * TURN_J + 1], Gi[2 * TURN_J + 1];
  for (int j = -TURN_J; j <= TURN_J; j++) {
    double w = D_TAU * j / T, den = a * a + w * w;                  /* -D e / (a + i w) */
    Gr[j + TURN_J] = -D * e * a / den + (j == 0 ? 1.0 : 0.0); Gi[j + TURN_J] = D * e * w / den;
  }
  double Ur = 0, Ui = 0, Vr = 0, Vi = 0;                           /* U: from the positive harmonics, V: the negative */
  for (int m = -M; m <= M; m++) {
    double km_r = Kr[m < 0 ? -m : m], km_i = m < 0 ? Ki[-m] : -Ki[m];   /* conj(K_m), K_-m = conj(K_m) */
    if (km_r == 0 && km_i == 0) continue;
    for (int n = -M; n <= M; n++) {
      int j = m - n; if (n == 0 || j < -TURN_J || j > TURN_J) continue;
      double rr = Rr[n < 0 ? -n : n], ri = n < 0 ? -Ri[-n] : Ri[n];
      double gr = Gr[j + TURN_J], gi = Gi[j + TURN_J];
      double pr = gr * rr - gi * ri, pi = gr * ri + gi * rr;      /* G_j R_n */
      double xr = km_r * pr - km_i * pi, xi = km_r * pi + km_i * pr;
      if (n > 0) { Ur += xr; Ui += xi; } else { Vr += xr; Vi += xi; }
    }
  }
  double c = Ur + Vr, sn = Vi - Ui, n2 = d_sqrt(c * c + sn * sn);   /* cross(angle) = cos · Re(U+V) + sin · Im(V-U) */
  if (n2 > 0) { r->rc = c / n2; r->rs = sn / n2; } else { r->rc = 1; r->rs = 0; }
}

static int rj_step(long budget)
{
  rumble_job *r = &RJ;
  int L = r->L;
  while (budget > 0) {
    switch (r->phase) {
    case 1:                                                      /* the hall's impulse, left then right */
      for (; r->c < 2 && budget > 0; ) {
        float *d = r->c ? im : re;
        for (; r->i < L && budget > 0; r->i++) {
          if (r->i < ir_len) {
            uint32_t sd = r->seed; sd ^= sd << 13; sd ^= sd >> 17; sd ^= sd << 5; r->seed = sd;
            double x = (double)sd / 2147483648.0 - 1;
            r->y = r->y * r->k + x * (1 - r->k);
            d[r->i] = (float)dbq_run(&r->hp, dbq_run(&r->lp, r->y * d_pow(1 - (double)r->i / ir_len, 1.6)));
            budget -= 16;
          } else { d[r->i] = (float)dbq_run(&r->hp, dbq_run(&r->lp, 0)); budget -= 2; }
        }
        if (r->i >= L) {
          r->c++; r->i = 0; r->y = 0;
          dbq_set(&r->lp, BQ_LP, 320, SR, 0.7, 0); dbq_set(&r->hp, BQ_HP, 32, SR, 0.7, 0);
        }
      }
      if (r->c >= 2) { fft_begin(&r->f, (uint32_t)L, 0); r->phase = 2; }
      break;
    case 2: if (fft_step(&r->f, &budget)) { r->phase = 3; r->i = 0; } break;
    case 3:
      for (; r->i < L && budget > 0; r->i++, budget--) { Hre[r->i] = re[r->i]; Him[r->i] = im[r->i]; }
      if (r->i >= L) { H_len = L; r->phase = 4; r->i = 0; }
      break;
    case 4:                                                      /* the kick into re */
      for (; r->i < L && budget > 0; r->i++, budget--) { re[r->i] = r->i < r->n ? r->kick[r->i] : 0.0f; im[r->i] = 0.0f; }
      if (r->i >= L) { fft_begin(&r->f, (uint32_t)L, 0); r->phase = 5; }
      break;
    case 5: if (fft_step(&r->f, &budget)) { rj_turn(r); r->phase = 6; r->i = 0; } break;
    case 6:                                                      /* Y = K * H: real part = kick*irL, imag = kick*irR */
      for (; r->i < L && budget > 0; r->i++, budget--) {
        float a = re[r->i], b = im[r->i], c0 = Hre[r->i], d0 = Him[r->i];
        float sn = r->i < L / 2 ? (float)r->rs : r->i > L / 2 ? -(float)r->rs : 0.0f, cs = r->i == 0 || r->i == L / 2 ? 1.0f : (float)r->rc;
        float c = c0 * cs - d0 * sn, d = c0 * sn + d0 * cs;           /* H turned: +angle below L/2, -angle above (both channels stay real) */
        re[r->i] = a * c - b * d; im[r->i] = a * d + b * c;
      }
      if (r->i >= L) { fft_begin(&r->f, (uint32_t)L, 1); r->phase = 7; }
      break;
    case 7: if (fft_step(&r->f, &budget)) { r->phase = 8; r->i = 0; r->len = r->need < L ? r->need : L; r->peak = 1e-9f; } break;
    case 8:
      for (; r->i < r->len && budget > 0; r->i++, budget--) {
        float a = vd_absf(re[r->i]), b = vd_absf(im[r->i]);
        if (a > r->peak) r->peak = a;
        if (b > r->peak) r->peak = b;
      }
      if (r->i >= r->len) { r->phase = 9; r->i = 0; }
      break;
    case 9: {
      float g = 1.0f / r->peak;
      for (; r->i < r->len && budget > 0; r->i++, budget--) { rmb_L[r->slot][r->i] = re[r->i] * g; rmb_R[r->slot][r->i] = im[r->i] * g; }
      if (r->i >= r->len) { rmb_len_c[r->slot] = r->len; r->phase = 0; return 1; }
      break; }
    default: return 1;
    }
  }
  return 0;
}

/* the whole rumble at once: for init */
static void make_rumble(int slot, const float *kick, int n)
{
  rj_begin(slot, kick, n, 0);
  while (!rj_step(1L << 30)) {}
}

/* ---- hand-over between the flows ------------------------------------------------------------------------------- */
static volatile int32_t cur_kick = -1, cur_rmb = -1;   /* control: the slots new hits play */
static volatile uint32_t kick_busy, rmb_busy;          /* audio: bit per slot a voice still plays */
static volatile int32_t run_req;                       /* control: own clock runs */
static volatile uint32_t start_seq;                    /* control counts up: own clock back to 0 */
#define QN 32
static volatile uint32_t qw, qr;                       /* live hits: control writes q[] then qw */
#define QH_OUT 1                                        /* send it as MIDI too (the VIBE's own keys, not MIDI in) */
#define QH_REC 2                                        /* played by hand: REC writes it into the steps */
#define QH_Q   4                                        /* played by hand on the VIBE or over MIDI: quantize may move it */
static struct { int lane, flags; float vel; } q[QN];
static volatile int32_t step_pub = -1;
static volatile float duck_pub, rlev_pub, out_pub, in_pub;

/* ---- the voices (audio flow) ---------------------------------------------------------------------------------- */
typedef struct { float b0, b1, b2, a1, a2, x1, x2, y1, y2; } bq;
static void bq_set(bq *f, int type, float fr, float qq)             /* biquad: 0 low-pass, 1 high-pass, 2 band-pass */
{
  double w = D_TAU * d_min(fr, SR * 0.45) / SR, c = d_cos(w), al = d_sin(w) / (2 * qq);
  double b0, b1, b2;
  if (type == 0) { b0 = (1 - c) / 2; b1 = 1 - c; b2 = b0; }
  else if (type == 1) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = b0; }
  else { b0 = al; b1 = 0; b2 = -al; }
  double a0 = 1 + al;
  f->b0 = (float)(b0 / a0); f->b1 = (float)(b1 / a0); f->b2 = (float)(b2 / a0);
  f->a1 = (float)(-2 * c / a0); f->a2 = (float)((1 - al) / a0);
  f->x1 = f->x2 = f->y1 = f->y2 = 0;
}
static inline float bq_run(bq *f, float x)
{
  float y = f->b0 * x + f->b1 * f->x1 + f->b2 * f->x2 - f->a1 * f->y1 - f->a2 * f->y2;
  f->x2 = f->x1; f->x1 = x; f->y2 = f->y1;
  f->y1 = (y > -1e-20f && y < 1e-20f) ? 0.0f : y;
  return f->y1;
}
static uint32_t ns = 0x9e3779b9;
static inline float noise(void) { ns ^= ns << 13; ns ^= ns >> 17; ns ^= ns << 5; return (float)ns / 2147483648.0f - 1.0f; }
static const float HAT_RATIOS[6] = { 1, 1.4828f, 1.8003f, 2.5461f, 2.6303f, 3.8968f };

#define KV 4
#define RV 8
#define DV 8
typedef struct { int on, slot, len, pos, rel; float vel; } play_v;  /* kick and rumble one-shots; rel: choke fade left */
typedef struct { int on, lane, t, len, nb, bn, sp; float vel, e1, e2, k1, k2, g, phs[6], inc[6]; bq f1, f2; } drum_v;
static play_v KVo[KV], RVo[RV];
static drum_v DVo[DV];
static float duck;
static int duck_atk, gate_left, choke_len = 192;
static bq rlp1, rlp2;
static float rlp_f = -1;
static uint32_t start_done;
static int32_t a_step = -1;
static double own_beat;

static float dk(float sec) { return vd_exp2(-1.442695f / (sec * SR > 1 ? sec * SR : 1)); }

static void hit(int lane, float vel)
{
  if (lane == L_KICK) {
    int s = cur_kick, r = cur_rmb;
    VIBE_ACQUIRE();
    if (s >= 0) {                                              /* one kick at a time: the last one is choked over 4 ms */
      int i = 0;
      for (int j = 0; j < KV; j++) if (KVo[j].on && !KVo[j].rel) KVo[j].rel = choke_len;
      while (i < KV && KVo[i].on) i++; if (i == KV) i = 0;
      KVo[i].on = 1; KVo[i].slot = s; KVo[i].len = kick_len_pub[s]; KVo[i].pos = 0; KVo[i].vel = vel; KVo[i].rel = 0; }
    if (r >= 0) { int i = 0, old = 0; for (; i < RV && RVo[i].on; i++) if (RVo[i].pos > RVo[old].pos) old = i; if (i == RV) i = old;
      RVo[i].on = 1; RVo[i].slot = r; RVo[i].len = rmb_len_pub[r]; RVo[i].pos = 0; RVo[i].vel = vel; }
    duck_atk = (int)(0.002f * SR); gate_left = (int)(0.01f * SR);
    vibe_gate_out(1);
    return;
  }
  if (lane == L_HAT) for (int i = 0; i < DV; i++) if (DVo[i].on && DVo[i].lane == L_OPEN) DVo[i].on = 0;   /* choke */
  int i = 0, old = 0;
  for (; i < DV && DVo[i].on; i++) if (DVo[i].t > DVo[old].t) old = i;
  if (i == DV) i = old;
  drum_v *v = &DVo[i];
  memset(v, 0, sizeof *v);
  v->on = 1; v->lane = lane; v->vel = vel; v->e1 = v->e2 = 1;
  if (lane == L_HAT || lane == L_OPEN) {
    float tone = lane == L_HAT ? P(P_HTONE) : 0.6f, dec = (lane == L_HAT ? P(P_HDEC) : P(P_ODEC)) / 1000.0f;
    float nz = lane == L_HAT ? 0.35f : 0.45f, base = 320 + 260 * tone;
    for (int k = 0; k < 6; k++) { v->phs[k] = (float)(vd_rand() >> 8) / 16777216.0f; v->inc[k] = base * HAT_RATIOS[k] / SR; }
    bq_set(&v->f1, 2, 7000 + 5000 * tone, 1.1f); bq_set(&v->f2, 1, 7000, 0.7f);
    v->len = (int)(dec * 3 * SR); v->k1 = dk(dec / 2.2f); v->g = (1 - nz) / 6; v->e2 = nz;
  } else {
    float dec = P(P_CDEC);
    bq_set(&v->f1, 2, 1150, 1.6f); bq_set(&v->f2, 1, 500, 0.7f);
    v->len = (int)((dec + 60) / 1000.0f * 3 * SR); v->sp = (int)(0.009f * SR); v->nb = 0; v->bn = 0; v->e1 = 0;
    v->k1 = dk(0.0045f); v->k2 = dk(dec / 1000.0f / 2.2f);
  }
}

static float drum(drum_v *v)
{
  float y;
  if (v->lane == L_CLAP) {
    if (v->t == v->nb && v->bn < 4) { v->e1 = v->bn == 3 ? 1.0f : 0.85f; v->bn++; v->nb += v->sp; }
    v->e1 *= v->k1;
    if (v->bn == 4) v->e2 *= v->k2;
    float env = v->bn == 4 ? vd_maxf(v->e1, v->e2 * 0.55f) : v->e1;
    y = bq_run(&v->f2, bq_run(&v->f1, noise())) * env * 3.2f;
  } else {
    float s = 0;
    for (int k = 0; k < 6; k++) { v->phs[k] += v->inc[k]; if (v->phs[k] > 1) v->phs[k] -= 1; s += v->phs[k] < 0.5f ? 1.0f : -1.0f; }
    v->e1 *= v->k1;
    float env = v->t < 24 ? v->e1 * (float)v->t / 24.0f : v->e1;
    y = bq_run(&v->f2, bq_run(&v->f1, s * v->g + noise() * v->e2)) * env * 3.6f;
  }
  if (++v->t >= v->len) v->on = 0;
  return y * v->vel;
}

/* the soft clipper: a wire below the knee, bends above, never past 1 */
static inline float clip_soft(float x)
{
  float a = vd_absf(x);
  if (a <= 0.5f) return x;
  float y = 0.5f + 0.5f * vd_tanh((a - 0.5f) / 0.5f);
  return x < 0 ? -y : y;
}

/* ---- the performance FX, in the audio flow ----------------------------------------------------------------------- */
#define RING_N (1 << 18)                       /* 2.7 s at 96 kHz: a beat at 60 bpm fits twice */
#define RING_M (RING_N - 1)
static float ringL[RING_N], ringR[RING_N];
static uint32_t rw, rstart;                    /* write head (counts up), where the slice begins */
static int rmode = -1, rfrozen, rstop, rph, rlen, rt;   /* the ring FX playing, recording held, fading out, slice */
static double rpos;                            /* TAPE: the read head behind the write head */
static float xf, rvel;                         /* live → ring crossfade, the press's velocity */
static inline float ring_rd(const float *b, uint32_t base, double off)
{
  uint32_t i = (uint32_t)off; float f = (float)(off - (double)i);
  float a = b[(base + i) & RING_M], c = b[(base + i + 1) & RING_M];
  return a + (c - a) * f;
}
static void ring_begin(int m, float bf)
{
  rmode = m; rph = 0; rt = 0; rstop = 0; rvel = fx_vel[m]; rfrozen = 0; rstart = rw;
  if (m <= FX_R8) rlen = (int)(bf / (float)(1 << m));               /* 1, 1/2, 1/4, 1/8 beat: the next one, repeated */
  else if (m == FX_PDOWN || m == FX_PUP) rlen = (int)(bf * 0.25f);
  else if (m == FX_REV) { rlen = (int)bf; rstart = rw - (uint32_t)rlen; rfrozen = 1; }   /* the last beat, backwards */
  else rpos = 0.0;                                                  /* TAPE */
  if (rlen < 64) rlen = 64;
  if (rlen > RING_N / 2) rlen = RING_N / 2;
}
static void ring_frame(float *L, float *R, float bf)
{
  float sL = *L, sR = *R, oL, oR;
  if (!rfrozen) { ringL[rw & RING_M] = sL; ringR[rw & RING_M] = sR; rw++; }
  if (rmode < 0) return;
  if (rmode == FX_TAPE) {                                           /* the platter slows to a halt in 2 .. 0.5 beats */
    float r = 1.0f - (float)rt / (bf * (2.0f - 1.5f * rvel)); if (r < 0) r = 0;
    float g = vd_minf(1.0f, r * 4.0f);
    oL = ring_rd(ringL, rstart, rpos) * g; oR = ring_rd(ringR, rstart, rpos) * g;
    rpos += r;
  } else {
    if (rph >= rlen) { rph = 0; rfrozen = 1; }                      /* the first round played live, recorded: now repeat it */
    double off;
    if (rmode == FX_REV) off = (double)(rlen - 1 - rph);
    else {
      float rate = 1.0f, t = vd_minf((float)rt / (bf * 2.0f), 1.0f) * (0.5f + 0.5f * rvel);   /* an octave in 2 beats */
      if (rmode == FX_PDOWN) rate = vd_exp2(-t); else if (rmode == FX_PUP) rate = vd_exp2(t);
      off = (double)rph * rate; while (off >= rlen) off -= rlen;
    }
    if (rfrozen) { oL = ring_rd(ringL, rstart, off); oR = ring_rd(ringR, rstart, off); } else { oL = sL; oR = sR; }
    float env = vd_minf(1.0f, (float)rph / 16.0f) * vd_minf(1.0f, (float)(rlen - rph) / 64.0f);   /* no click at the seams */
    oL *= env; oR *= env; rph++;
  }
  rt++;
  xf += rstop ? -1.0f / 128.0f : 1.0f / 128.0f;
  if (xf > 1) xf = 1;
  if (xf <= 0) { xf = 0; if (rstop) { rmode = -1; rfrozen = 0; rstop = 0; return; } }
  *L = sL + (oL - sL) * xf; *R = sR + (oR - sR) * xf;
}

/* the filter: a state-variable filter (trapezoidal) per side; one mode at a time, the newest held */
typedef struct { float c1, c2; } svf_t;
static svf_t fsL, fsR;
static int fmode = -1, fcnt;
static float famt, ft, fvel, fg = 0.5f, fk = 1.4f;
static inline void svf(svf_t *s, float x, float g, float k, float *lo, float *bp, float *hi)
{
  float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
  float v3 = x - s->c2, v1 = a1 * s->c1 + a2 * v3, v2 = s->c2 + a2 * s->c1 + a3 * v3;
  s->c1 = 2.0f * v1 - s->c1; s->c2 = 2.0f * v2 - s->c2;
  *lo = v2; *bp = v1; *hi = x - k * v1 - v2;
}
static float tan_pi(float fc) { float t = vd_clamp(fc, 10.0f, 0.45f * SR) / SR * 0.5f; return vd_sin(t) / vd_sin(t + 0.25f); }   /* tan(pi fc / SR) */
static void filter_frame(float *L, float *R, int want, float bf)
{
  if (want >= 0 && want != fmode) { fmode = want; ft = 0; fvel = fx_vel[want]; fcnt = 0; }
  if (fmode < 0) return;
  int held = want == fmode;
  if (held) {
    ft += 1.0f;
    famt = fmode <= FX_HP ? vd_minf(1.0f, ft / (2.0f * bf)) : vd_minf(1.0f, ft / (0.03f * SR));   /* sweeps: 2 beats */
  } else if ((famt -= 1.0f / (0.05f * SR)) <= 0) { famt = 0; fmode = -1; fsL.c1 = fsL.c2 = fsR.c1 = fsR.c2 = 0; return; }
  if ((fcnt++ & 7) == 0) {                                          /* the coefficients every 8 frames */
    float a = famt, fc;
    if (fmode == FX_LP) { float t = 150.0f + 450.0f * (1.0f - fvel); fc = 18000.0f * vd_exp2(a * vd_log2(t / 18000.0f)); fk = 1.3f - 0.8f * a; }
    else if (fmode == FX_HP) { float t = 1200.0f + 2800.0f * fvel; fc = 20.0f * vd_exp2(a * vd_log2(t / 20.0f)); fk = 1.3f - 0.8f * a; }
    else if (fmode == FX_BP) { fc = 1300.0f; fk = 1.4f; }
    else { fc = 2400.0f * vd_exp2(vd_minf(1.0f, ft / bf) * vd_log2(350.0f / 2400.0f)); fk = 0.18f; }
    fg = tan_pi(fc);
  }
  float lo, bp, hi, yL, yR;
  svf(&fsL, *L, fg, fk, &lo, &bp, &hi); yL = fmode == FX_LP ? lo : fmode == FX_HP ? hi : fmode == FX_BP ? bp * 2.2f : vd_tanh(lo * 1.5f);
  svf(&fsR, *R, fg, fk, &lo, &bp, &hi); yR = fmode == FX_LP ? lo : fmode == FX_HP ? hi : fmode == FX_BP ? bp * 2.2f : vd_tanh(lo * 1.5f);
  if (fmode <= FX_HP) { *L = yL; *R = yR; }                         /* the sweeps open fully: they are the signal */
  else { *L += (yL - *L) * famt; *R += (yR - *R) * famt; }
}

/* the throws: a ping-pong delay (dotted 8th, dub-filtered feedback) and a dark hall (4 lines, Hadamard); the send
   follows the pad, the tail rings on after it */
#define DLY_N (1 << 17)
#define DLY_M (DLY_N - 1)
#define FDN_N (1 << 14)
#define FDN_M (FDN_N - 1)
static float dlyL[DLY_N], dlyR[DLY_N], fdn[4][FDN_N];
static uint32_t dw, hw;
static float dsend, dvel, dlpL, dlpR, dhpL, dhpR, hsend, hlp[4], hgain[4], hdamp;
static int hlen[4];
static float crL, crR, crph = 1.0f, nkg = 1.0f;
static void fx_init(void)
{
  static const int BASE[4] = { 1931, 2311, 2753, 3163 };
  for (int i = 0; i < 4; i++) {
    hlen[i] = (int)((float)BASE[i] * SR / 48000.0f); if (hlen[i] > FDN_N - 1) hlen[i] = FDN_N - 1;
    hgain[i] = vd_exp2(-3.0f * 3.321928f * (float)hlen[i] / (SR * 2.8f));    /* RT60 2.8 s */
  }
  hdamp = 1.0f - vd_exp2(-1.442695f * 6.2831853f * 3000.0f / SR);
}
static void throws_frame(float *L, float *R, float bf)
{
  float m = (*L + *R) * 0.5f;
  /* delay */
  dsend += ((fx_on[FX_DLY] ? 1.0f : 0.0f) - dsend) * 0.005f;
  int dt = (int)(0.75f * bf); if (dt > DLY_N - 1) dt = DLY_N - 1; if (dt < 1) dt = 1;
  float rl = dlyL[(dw - (uint32_t)dt) & DLY_M], rr = dlyR[(dw - (uint32_t)dt) & DLY_M];
  float fb = 0.45f + 0.3f * dvel;
  dlpL += (rr - dlpL) * 0.3f; dhpL += (dlpL - dhpL) * 0.02f;          /* into the left: the right's echo, dark and thin */
  dlpR += (rl - dlpR) * 0.3f; dhpR += (dlpR - dhpR) * 0.02f;
  dlyL[dw & DLY_M] = m * dsend + vd_tanh((dlpL - dhpL) * fb);
  dlyR[dw & DLY_M] = vd_tanh((dlpR - dhpR) * fb);
  dw++;
  /* hall */
  hsend += ((fx_on[FX_HALL] ? 1.0f : 0.0f) - hsend) * 0.005f;
  float o[4];
  for (int i = 0; i < 4; i++) { float x = fdn[i][(hw - (uint32_t)hlen[i]) & FDN_M]; hlp[i] += (x - hlp[i]) * hdamp; o[i] = hlp[i]; }
  float h0 = o[0] + o[1] + o[2] + o[3], h1 = o[0] - o[1] + o[2] - o[3], h2 = o[0] + o[1] - o[2] - o[3], h3 = o[0] - o[1] - o[2] + o[3];
  float in = m * hsend * 0.6f;
  fdn[0][hw & FDN_M] = in + 0.5f * h0 * hgain[0]; fdn[1][hw & FDN_M] = in + 0.5f * h1 * hgain[1];
  fdn[2][hw & FDN_M] = in + 0.5f * h2 * hgain[2]; fdn[3][hw & FDN_M] = in + 0.5f * h3 * hgain[3];
  hw++;
  *L += rl * 0.6f + (o[0] + o[2]) * 0.35f;
  *R += rr * 0.6f + (o[1] + o[3]) * 0.35f;
}
/* crush: fewer bits and a lower rate – then a low-pass at the new rate's Nyquist, so the mirror images the rate
   makes (the high whine) stay out and what is left is grit */
static svf_t crfL, crfR;
static void crush_frame(float *L, float *R)
{
  if (!fx_on[FX_CRUSH]) { crph = 1.0f; crfL.c1 = crfL.c2 = crfR.c1 = crfR.c2 = 0; return; }
  float a = fx_vel[FX_CRUSH], lv = vd_exp2(10.0f - 5.0f * a), d = 1.0f + a * 9.0f;   /* 10 .. 5 bits, rate / 1 .. 10 */
  crph += 1.0f / d;
  if (crph >= 1.0f) {
    crph -= 1.0f;
    crL = (float)(int)(*L * lv + (*L >= 0 ? 0.5f : -0.5f)) / lv;
    crR = (float)(int)(*R * lv + (*R >= 0 ? 0.5f : -0.5f)) / lv;
  }
  float g = tan_pi(vd_clamp(0.45f * SR / d, 1500.0f, 7000.0f)), lo, bp, hi;
  svf(&crfL, crL, g, 1.2f, &lo, &bp, &hi); *L = lo;
  svf(&crfR, crR, g, 1.2f, &lo, &bp, &hi); *R = lo;
}

/* note repeat and the overdub */
static double pbeat;                           /* a beat that always runs (the sequencer's while it plays) */
static double nr_next[LANES];
static int nr_was[LANES];
static int32_t skip_s[LANES] = { -1, -1, -1, -1 };   /* a step the overdub just played by hand: not twice */
static int a_len[LANES] = { 16, 16, 16, 16 };        /* the lanes' lengths (polymeter): a step is s % length */
static int scn_hold;                                  /* frames the scene's lengths outrank the parameters */
static void rec_hit(int l, float vel, double b)
{
  if (!rec_on || b < 0.0) return;
  int32_t s = (int32_t)(b * 4.0 + 0.5);                             /* the nearest 16th */
  float v = vel >= 0.9f ? 1.0f : vel >= 0.55f ? 0.8f : 0.42f;
  int k = s % a_len[l];
  if (pat[l][k] < v) pat[l][k] = v;
  if (s > a_step) skip_s[l] = s;
}
/* quantize: a hit played by hand goes to the nearest point of the grid (1/16 with the swing, 1/8, 1/4) – a little late
   (up to 30 % of the grid): now, written to the point just past; earlier: it waits for the next point (STRENGTH: part
   of the way). The waiting hits: */
static void midi_hit(int l, float vel, int frame);
#define PN 32
static struct { int lane, flags; float vel; double at; } pend[PN];
static int pn;
static int32_t played_s[LANES] = { -1, -1, -1, -1 };      /* the step the sequencer last played a lane on */
static double grid_pos(int64_t j, double g, float swing) { double p = (double)j * g; if (g < 0.3 && (j & 1)) p += swing * 0.66 * 0.25; return p; }
static void quant_hit(int l, float v, int fl, double b, double g, float swing, float str)
{
  int64_t j = (int64_t)(b / g); double p0 = grid_pos(j, g, swing);
  if (p0 > b) { j--; p0 = grid_pos(j, g, swing); }
  double p1 = grid_pos(j + 1, g, swing);
  if (b - p0 <= 0.3 * (p1 - p0) || pn >= PN) {                     /* late (or no room): now */
    hit(l, v); if (fl & QH_OUT) midi_hit(l, v, 0); if (fl & QH_REC) rec_hit(l, v, p0);
    return;
  }
  pend[pn].lane = l; pend[pn].flags = fl; pend[pn].vel = v; pend[pn].at = b + (p1 - b) * str; pn++;
  if (fl & QH_REC) rec_hit(l, v, p1);
}

/* ---- MIDI out: the audio flow is the queue's only writer (notes, START / STOP; the SDK adds the clock) ---------- */
static int mo_note[LANES] = { -1, -1, -1, -1 }, mo_ch[LANES], mo_left[LANES], mo_run;
static volatile uint64_t mo_t[LANES];                  /* when a lane last sent (the MIDI page's lights) */
static int mo_mode, mo_map, mo_och;
static float mo_learn[LANES];
static void midi_off(int l, int frame)
{
  if (mo_note[l] < 0) return;
  vibe_midi_send_at((uint8_t)(0x80 | mo_ch[l]), (uint8_t)mo_note[l], 0, frame);
  mo_note[l] = -1;
}
static void midi_hit(int l, float vel, int frame)
{
  if (!(mo_mode & 1)) return;
  int v = (int)(vel * 127.0f + 0.5f); if (v < 1) v = 1; if (v > 127) v = 127;
  midi_off(l, frame);
  mo_note[l] = out_note(mo_map, l, mo_learn) & 127; mo_ch[l] = mo_och;
  vibe_midi_send_at((uint8_t)(0x90 | mo_ch[l]), (uint8_t)mo_note[l], (uint8_t)v, frame);
  mo_left[l] = (int)(0.03f * SR);                      /* a drum: 30 ms of gate is plenty */
  mo_t[l] = vibe_frames();
}

void vibe_on_audio(const float *in, float *out_l, float *out_r, int frames)
{
  const float *i1 = vibe_input(0), *i2 = vibe_input(1);
  if (!i1) i1 = in;
  /* the clock */
  uint32_t st = start_seq;
  const vibe_transport_info *tp = vibe_transport();
  int host = tp->has && tp->playing && tp->bpm > 0.0f;
  mo_mode = PI_(P_MOUT); mo_map = PI_(P_MMAP); mo_och = PI_(P_MOUTCH) & 15;
  for (int l = 0; l < LANES; l++) mo_learn[l] = P(P_LN0 + l);
  vibe_clock_out(mo_mode & 2); vibe_tempo_set(P(P_TEMPO));    /* (silent by itself while a host leads) */
  if (st != start_done) { own_beat = 0; a_step = -1; start_done = st; if ((mo_mode & 2) && !host) vibe_transport_out(1); mo_run = 1; }
  if (mo_run && !run_req) { if ((mo_mode & 2) && !host) vibe_transport_out(0); mo_run = 0; }
  int running = host || run_req;
  float bpm = host ? tp->bpm : P(P_TEMPO);
  double beat = host ? tp->beat : own_beat, dbeat = (double)bpm / 60.0 / (double)SR;
  float swing = P(P_SWING);
  /* live hits */
  uint32_t w = qw;
  VIBE_ACQUIRE();
  int qz = PI_(P_QUANT);
  double qg = qz == 1 ? 0.25 : qz == 2 ? 0.5 : 1.0;
  float qstr = P(P_QSTR) / 100.0f;
  if (scn_hold > 0) scn_hold -= frames; else for (int l = 0; l < LANES; l++) a_len[l] = PI_(P_LEN0 + l) + 1;
  for (uint32_t k = qr; k != w; k++) {
    int l = q[k % QN].lane, fl = q[k % QN].flags; float v = q[k % QN].vel;
    if (!running) fl &= ~QH_REC;
    if (qz && running && beat >= 0.0 && (fl & QH_Q)) { quant_hit(l, v, fl, beat, qg, swing, qstr); continue; }
    hit(l, v);
    if (fl & QH_OUT) midi_hit(l, v, 0);
    if (fl & QH_REC) rec_hit(l, v, beat);
  }
  if (!running && pn) { for (int i = 0; i < pn; i++) hit(pend[i].lane, pend[i].vel); pn = 0; }   /* stopped: what waits plays */
  /* fill: held a quarter second = a fill until let go; a tap = the next half bar that leads into a bar */
  static int fh, fill_done, fill_bar = -1, fill_k, fill_cur, fill_pos, fill_half;
  fh = fill_hold ? fh + frames : 0;
  int fill_mom = fh > (int)(0.25f * SR);
  if (fill_tap != fill_done) { fill_done = fill_tap; int32_t a = a_step < 0 ? 0 : a_step; fill_bar = (a & 15) < 8 ? a >> 4 : (a >> 4) + 1; }
  VIBE_RELEASE(); qr = w;
  /* the performance: which ring FX and filter are wanted (the newest held), note repeat */
  float bf = 60.0f / bpm * SR;
  int rwant = -1, fwant = -1; uint32_t rbest = 0, fbest = 0;
  for (int i = FX_R1; i <= FX_REV; i++) if (fx_on[i] && fx_seq[i] >= rbest) { rbest = fx_seq[i]; rwant = i; }
  for (int i = FX_LP; i <= FX_WASH; i++) if (fx_on[i] && fx_seq[i] >= fbest) { fbest = fx_seq[i]; fwant = i; }
  if (fx_on[FX_DLY]) dvel = fx_vel[FX_DLY];
  float nkt = fx_on[FX_NOKICK] ? 0.0f : 1.0f;
  double nr_rate = NR_BEATS[PI_(P_NRATE) % 6];
  int nr_h[LANES], any_was = 0; float nr_v[LANES];
  for (int l = 0; l < LANES; l++) { nr_h[l] = nr_on && nr_held[l] > 0; nr_v[l] = nr_vel[l]; any_was |= nr_was[l]; }
  if (running) pbeat = beat;
  for (int l = 0; l < LANES; l++) {
    if (nr_h[l] && !nr_was[l] && !running && !any_was) pbeat = 0.0;              /* stopped: the grid starts at the press */
    if (nr_h[l] && (!nr_was[l] || nr_next[l] - pbeat > nr_rate * 1.01 || pbeat - nr_next[l] > nr_rate)) {
      nr_next[l] = ((double)(int64_t)(pbeat / nr_rate) + 1.0) * nr_rate;
      if (!nr_was[l] && nr_next[l] - pbeat < nr_rate * 0.3) nr_next[l] += nr_rate;   /* not a flam right after the press */
    }
    nr_was[l] = nr_h[l];
  }

  float lv[LANES] = { P(P_LV0), P(P_LV1), P(P_LV2), P(P_LV3) };
  for (int i = 0; i < LANES; i++) lv[i] *= lv[i];
  float rlev = P(P_RLEVEL); rlev = 3.4f * rlev * vd_sqrt(rlev);        /* 0.6 (the default) = what 1.0 was before 0.6.1 */
  float tf = 70.0f + P(P_RTONE) * 220.0f;
  if (tf != rlp_f) {                                             /* coefficients only, the state stays */
    bq a = rlp1, b = rlp2; bq_set(&rlp1, 0, tf, 0.6f); bq_set(&rlp2, 0, tf, 0.6f);
    rlp1.x1 = a.x1; rlp1.x2 = a.x2; rlp1.y1 = a.y1; rlp1.y2 = a.y2; rlp2.x1 = b.x1; rlp2.x2 = b.x2; rlp2.y1 = b.y1; rlp2.y2 = b.y2;
    rlp_f = tf;
  }
  /* rumble drive: up to +12 dB into the clipper, half given back */
  float push = vd_exp2(P(P_RDRIVE) * 12.0f / 6.0206f), gin = 0.3f * push, gout = 1.0f / vd_sqrt(push);
  float depth = P(P_DUCK), beat_frames = 60.0f / bpm * SR;
  float rel = P(P_RELEASE) * beat_frames; if (rel < 64) rel = 64;
  float dcoef = vd_exp2(-4.6f * 1.442695f / rel);
  float ing = P(P_INGAIN), scd = P(P_SCDEPTH);
  float md = P(P_MDRIVE), mpre = 1.0f + md * 3.0f, mpost = 1.0f / (1.0f + md * 1.2f);
  float vol = P(P_VOLUME); vol *= vol;
  float rpk = 0, opk = 0, ipk = 0;
  uint32_t kb = 0, rb = 0;

  for (int n = 0; n < frames; n++) {
    int edge = !running;                                         /* a 16th begins here (stopped: every frame) */
    if (running && beat >= 0.0) {                                /* the step, with swing on the odd sixteenths */
      double t16 = beat * 4.0;
      int32_t s = (int32_t)t16;
      if ((s & 1) && (float)(t16 - (double)s) < swing * 0.66f) s--;
      if (s != a_step) {
        a_step = s; edge = 1;
        int k = s & 15;
        if (k == 0) {                                            /* the bar's first step: queued changes land here */
          VIBE_ACQUIRE();
          for (int l = 0; l < LANES; l++) {
            int32_t sq = q_seq[l];
            if (sq != q_done[l]) { const float *b = book_val[l][q_idx[l]]; for (int j = 0; j < 16; j++) pat[l][j] = b[j]; q_done[l] = sq; }
            mute_act[l] = mute_req[l];
          }
          int32_t ss = scn_seq;
          if (ss != scn_done) {                                   /* a scene: its steps, mutes and lengths, here */
            for (int l = 0; l < LANES; l++) { for (int j = 0; j < 16; j++) pat[l][j] = scn_pat[l][j]; mute_act[l] = scn_mute[l]; a_len[l] = scn_len[l]; }
            scn_hold = (int)(0.25f * SR);
            VIBE_RELEASE(); scn_done = ss;
          }
        }
        if (fill_bar >= 0 && (s >> 4) > fill_bar) fill_bar = -1;
        int was = fill_cur;
        fill_cur = fill_mom || (fill_bar >= 0 && (s >> 4) == fill_bar && k >= 8);
        if (fill_cur && !was) fill_k = 0;
        fill_half = 0;
        if (fill_cur) {                                          /* the fill: 8 steps, round and round while held */
          int pos = fill_mom ? (fill_k++ & 7) : (k & 7);
          float ramp = 0.42f + 0.58f * (float)pos / 7.0f;
          static const uint8_t FK[8] = { 1, 0, 0, 2, 1, 0, 2, 2 };   /* kick: X . . x X . x x */
          if (FK[pos]) { float v = FK[pos] == 1 ? 1.0f : 0.8f; hit(L_KICK, v); midi_hit(L_KICK, v, n); }
          hit(L_CLAP, ramp); midi_hit(L_CLAP, ramp, n);          /* the clap rolls up */
          hit(L_HAT, 0.8f); midi_hit(L_HAT, 0.8f, n);
          fill_pos = pos;
          for (int l = 0; l < LANES; l++) played_s[l] = s;
        } else for (int l = 0; l < LANES; l++) {
          if (mute_act[l]) continue;
          if (skip_s[l] == s) { skip_s[l] = -1; continue; }      /* played by hand a moment ago (REC) */
          float v = pat[l][s % a_len[l]];
          if (v < 0) v = (vd_rand() & 1) ? -v : 0.0f;
          if (v > 0) { hit(l, v); midi_hit(l, v, n); played_s[l] = s; }
        }
        step_pub = s;
      }
    }
    if (fill_cur && fill_pos >= 6 && !fill_half && running) {   /* the last two: the clap in 32nds */
      double t16 = beat * 4.0;
      if (t16 - (double)a_step >= 0.5) { fill_half = 1; float v = 0.42f + 0.58f * (float)fill_pos / 7.0f; hit(L_CLAP, v); midi_hit(L_CLAP, v, n); }
    }
    /* quantized hits that were waiting */
    for (int i = 0; i < pn; i++) if (pbeat >= pend[i].at) {
      int l = pend[i].lane; int32_t ps = (int32_t)(pend[i].at * 4.0 + 0.5);
      if (played_s[l] != ps) { hit(l, pend[i].vel); if (pend[i].flags & QH_OUT) midi_hit(l, pend[i].vel, n); }
      pend[i--] = pend[--pn];
    }
    /* note repeat: the held keys' lanes on the grid */
    for (int l = 0; l < LANES; l++) if (nr_h[l] && pbeat >= nr_next[l]) {
      hit(l, nr_v[l]); midi_hit(l, nr_v[l], n); if (running) rec_hit(l, nr_v[l], pbeat);
      nr_next[l] += nr_rate;
    }
    /* the ring FX switch on a 16th */
    if (edge && rwant != (rstop ? -1 : rmode)) { if (rwant >= 0) ring_begin(rwant, bf); else if (rmode >= 0) rstop = 1; }
    /* the duck: 2 ms up, then down over RELEASE beats */
    if (duck_atk > 0) { duck += (1.0f - duck) * 0.08f; duck_atk--; } else duck *= dcoef;
    if (gate_left > 0 && --gate_left == 0) vibe_gate_out(0);
    for (int l = 0; l < LANES; l++) if (mo_note[l] >= 0 && --mo_left[l] <= 0) midi_off(l, n);

    float kick = 0, rl = 0, rr = 0, dr = 0;
    for (int i = 0; i < KV; i++) if (KVo[i].on) {
      play_v *v = &KVo[i];
      float kg = v->vel;
      if (v->rel) { kg *= (float)v->rel / (float)choke_len; if (--v->rel == 0) v->on = 0; }
      kick += kick_buf[v->slot][v->pos] * kg;
      kb |= 1u << v->slot;
      if (++v->pos >= v->len) v->on = 0;
    }
    for (int i = 0; i < RV; i++) if (RVo[i].on) {
      play_v *v = &RVo[i];
      rl += rmb_L[v->slot][v->pos] * v->vel; rr += rmb_R[v->slot][v->pos] * v->vel;
      rb |= 1u << v->slot;
      if (++v->pos >= v->len) v->on = 0;
    }
    for (int i = 0; i < DV; i++) if (DVo[i].on) dr += drum(&DVo[i]) * lv[DVo[i].lane];
    /* the rumble: saturate, low-pass twice (the harmonics back out), duck */
    float rm = (rl + rr) * 0.5f, side = (rl - rr) * 0.5f;
    float sat = clip_soft(rm * gin) * gout;
    float low = bq_run(&rlp2, bq_run(&rlp1, sat));
    float g = (1.0f - depth * duck) * rlev;
    float rL = (low + side * 0.15f * gout) * g, rR = (low - side * 0.15f * gout) * g;
    if (vd_absf(low * g) > rpk) rpk = vd_absf(low * g);
    /* the input through the sidechain */
    float xl = 0, xr = 0;
    if (ing > 0.0f) {
      float a = i1 ? i1[n] : 0.0f, b = i2 ? i2[n] : a;
      float sg = ing * ing * 2.0f * (1.0f - scd * duck);
      xl = a * sg; xr = b * sg;
      if (vd_absf(a) > ipk) ipk = vd_absf(a);
    } else if (i1 && vd_absf(i1[n]) > ipk) ipk = vd_absf(i1[n]);
    nkg += (nkt - nkg) * 0.004f;                                 /* NO KICK: the kick and its rumble out */
    float k = kick * lv[L_KICK] * nkg;
    float bL = k + dr + rL * nkg, bR = k + dr + rR * nkg;          /* the drums, through the performance FX */
    ring_frame(&bL, &bR, bf);
    filter_frame(&bL, &bR, fwant, bf);
    crush_frame(&bL, &bR);
    throws_frame(&bL, &bR, bf);
    float L = (bL + xl) * mpre, R = (bR + xr) * mpre;
    L = vd_tanh(L) * mpost * vol; R = vd_tanh(R) * mpost * vol;
    out_l[n] = L; out_r[n] = R;
    float a = vd_maxf(vd_absf(L), vd_absf(R)); if (a > opk) opk = a;
    beat += dbeat; pbeat += dbeat;
  }
  if (!host && run_req) own_beat = beat;
  fill_on_pub = fill_cur && running;
  kick_busy = kb; rmb_busy = rb;
  duck_pub = duck; rlev_pub = rpk; out_pub = opk; in_pub = ipk;
}

/* ---- control flow -------------------------------------------------------------------------------------------- */
enum { PG_KICK, PG_PUNCH, PG_DRUMS, PG_SIDE, PG_RUMBLE, PG_SEQ, PG_MIDI, PG_TRACKS, PG_COUNT };   /* K6: TRACKS, again and again SEQ, MIDI */
static const char *const PAGE_NAME[PG_COUNT] = { "KICK", "PUNCH", "DRUMS", "SIDE", "RUMBLE", "SEQ", "MIDI", "TRACKS" };
static const int MAP[PG_COUNT][4] = {
  { K_TUNE, K_FROM, K_SWEEP, K_DECAY },
  { K_CLICK, K_DRIVE, K_MODE, K_TAIL },
  { P_HDEC, P_HTONE, P_ODEC, P_CDEC },
  { P_INGAIN, P_SCDEPTH, P_MDRIVE, P_VOLUME },
  { P_RLEVEL, P_RTONE, P_RDRIVE, P_DUCK },
  { P_TEMPO, P_SWING, P_NRATE, -1 },       /* SEQ: 4 = the lane's level */
  { P_MMAP, P_MINCH, P_MOUTCH, P_MOUT },
  { -1, -1, -1, -1 } };                    /* TRACKS: the four lanes on the cursor's step */
static int page, lane, preset, help, running_c, shift;
static int tcur, k6_seq;                              /* TRACKS: the cursor's step; K6 comes back to SEQ when it was left there */
/* SHIFT + RETURN: K1-K6 play the drums, as the VIBE's keys do (overdub, note repeat, quantize, MIDI out) */
static int k_drums, kd_down[6];
static const struct { const char *name; int lane; float vel; } KD[6] = {
  { "KICK", L_KICK, 0.8f }, { "HAT", L_HAT, 0.8f }, { "OPEN", L_OPEN, 0.8f }, { "CLAP", L_CLAP, 0.8f },
  { "ACCENT", L_KICK, 1.0f }, { "GHOST", L_HAT, 0.42f } };
/* the keys that perform: LEFT note repeat, RIGHT fill (SHIFT: FX) – not on every panel, so also SHIFT + OCT+ the FX, SHIFT + OCT-
   the fill, and while K1-K6 are drums OCT- the note repeat, OCT+ the fill. On the VIBE Box OCT- / OCT+ are the keys - / + */
enum { PK_NONE, PK_FX, PK_FILL, PK_NR };
static int perf_was[4];                                /* LEFT RIGHT OCT- OCT+: what the key held down does */
static int perf_role(int i)
{
  if (i == 0) return PK_NR;
  if (i == 1) return shift ? PK_FX : PK_FILL;
  if (i == 2) return shift ? PK_FILL : k_drums ? PK_NR : PK_NONE;
  return shift ? PK_FX : k_drums ? PK_FILL : PK_NONE;
}
static int f5_lane = -1, f5_shift; static uint64_t f5_t;   /* F5 down: its lane (-1: up), SHIFT at the press, since when */
static int f5_held(void) { return vibe_frames() - f5_t >= (uint64_t)SR; }
static int fx_cur, fx_held = -1; static float fx_amt = 0.8f;   /* the FX without pads: the one picked, the one held, its amount */
/* a K key lit for its page (the pages behind K6 light K6) */
static int k_page(int i) { return i == page || (i == PG_SEQ && page > PG_SEQ); }
static int learn = -1;                                /* the MIDI page: the lane waiting for its note (ENTER), -1 none */
static uint64_t mi_t[LANES];                          /* when a lane was last played from outside (the MIDI page's lights) */
static uint32_t kick_ver = 1, kick_done, rmb_ver;     /* kick values changed / rendered / rumble made for */
static uint64_t last_kick_change, last_render;
static int calls;
static float wave[200];                               /* the kick's picture */
static uint32_t pad_shown[16];

static int free_slot(int cur, uint32_t busy)
{
  for (int i = 0; i < SLOTS; i++) if (i != cur && !(busy & (1u << i))) return i;
  return -1;
}

static void picture(int s)
{
  int n = kick_len_c[s], span = (int)(0.6f * SR);
  for (int x = 0; x < 200; x++) {
    int a = x * span / 200, b = (x + 1) * span / 200;
    float m = 0;
    for (int i = a; i < b && i < n; i++) if (vd_absf(kick_buf[s][i]) > m) m = vd_absf(kick_buf[s][i]);
    wave[x] = m;
  }
}

/* The kick and the rumble are made in portions, one per audio block (the host runs audio, events and drawing on one
   thread): while a knob turns a quick preview (no oversampling), 250 ms after it rests the real kick at 4×, 300 ms
   after that the rumble. */
#define WORK_BUDGET 40000L                                   /* ~0.5–0.9 ms native per portion */
static int kr_slot = -1, kr_os, kick_final = 1, rj_on;
static uint32_t kr_ver;
static uint64_t last_work;

static float rmb_bpm, seen_bpm, rmb_duck, rmb_rel, rmb_tone, seen_dr;   /* what the live rumble was turned for / last seen */
static uint64_t bpm_moved;
static float bake_bpm(void)                         /* the tempo the hits come at: the host's while it plays, else our own */
{
  const vibe_transport_info *t = vibe_transport();
  return t->has && t->playing && t->bpm > 0.0f ? t->bpm : P(P_TEMPO);
}

static void service(void)
{
  uint64_t now = vibe_frames();
  calls++;
  if (now == last_work && calls < 8) return;                  /* one portion per audio block (or every 8 calls without audio) */
  last_work = now; calls = 0;

  if (kr_slot >= 0) {                                          /* a kick in the making */
    if (kr_step(WORK_BUDGET)) {
      int s = kr_slot;
      kick_len_c[s] = KR.n;
      kick_len_pub[s] = kick_len_c[s];
      VIBE_RELEASE();
      cur_kick = s;
      kick_done = kr_ver; kick_final = kr_os == 4; last_render = now;
      kr_slot = -1;
      picture(s);
    }
    return;
  }
  if (rj_on) {                                                 /* a rumble in the making: dropped if the kick moved on */
    if (kick_ver != RJ.ver || !kick_final) { rj_on = 0; return; }
    if (rj_step(WORK_BUDGET)) {
      rmb_len_pub[RJ.slot] = rmb_len_c[RJ.slot];
      VIBE_RELEASE();
      cur_rmb = RJ.slot;
      rmb_ver = RJ.ver; rmb_bpm = RJ.bpm; rmb_duck = RJ.duck; rmb_rel = RJ.rel; rmb_tone = RJ.tone;
      rj_on = 0;
    }
    return;
  }
  int turning = now - last_kick_change < (uint64_t)(SR * 0.25f);
  if (kick_ver != kick_done || (!kick_final && !turning)) {
    int s = free_slot(cur_kick, kick_busy);
    if (s >= 0) {
      for (int i = 0; i < K_COUNT; i++) kp[i] = P(i);
      kr_os = turning ? 1 : 4;
      kr_ver = kick_ver;
      kr_begin(kp, SR, kick_buf[s], kr_os);
      kr_slot = s;
    }
    return;
  }
  float b = bake_bpm();
  float dr = P(P_DUCK) * 7.0f + P(P_RELEASE) + P(P_RTONE) * 53.0f;
  if (b != seen_bpm || dr != seen_dr) { seen_bpm = b; seen_dr = dr; bpm_moved = now; }
  int bpm_off = (vd_absf(b - rmb_bpm) > 0.01f * rmb_bpm || vd_absf(P(P_DUCK) - rmb_duck) > 0.03f || vd_absf(P(P_RELEASE) - rmb_rel) > 0.03f
                 || vd_absf(P(P_RTONE) - rmb_tone) > 0.03f)
                && now - bpm_moved > (uint64_t)(SR * 0.55f);      /* a new tempo, duck or release: the turn again */
  if (kick_final && (rmb_ver != kick_done || bpm_off) && now - last_kick_change > (uint64_t)(SR * 0.55f)) {
    int s = free_slot(cur_rmb, rmb_busy);
    if (s >= 0 && cur_kick >= 0) { rj_begin(s, kick_buf[cur_kick], kick_len_c[cur_kick], kick_done); rj_on = 1; }
  }
}

static void kick_changed(void) { kick_ver++; last_kick_change = vibe_frames(); }

static void queue_hit(int l, float vel, int flags)
{
  uint32_t w = qw;
  if (w - qr >= QN) return;
  q[w % QN].lane = l; q[w % QN].vel = vel; q[w % QN].flags = flags;
  VIBE_RELEASE();
  qw = w + 1;
}

static void set_preset(int i)
{
  float p[K_COUNT];
  preset = (i % NKP + NKP) % NKP;
  kick_preset_apply(preset, p);
  for (int k = 0; k < K_COUNT; k++) vibe_param_set(k, p[k]);
  kick_changed();
}

static void labels(void)
{
  static const char *const F[6] = { "KICK", "HAT", "OPEN", "CLAP", "PATTRN", "PRESET" };
  for (int i = 0; i < 6; i++) vibe_label(VB_F1 + i, F[i]);
  static const char *const SC[6] = { "SCENE 1", "SCENE 2", "SCENE 3", "SCENE 4", "SCENE 5", "SCENE 6" };
  for (int i = 0; i < 6; i++) { vibe_label(VB_K1 + i, shift ? SC[i] : k_drums ? KD[i].name : PAGE_NAME[k_page(i) ? page : i]);
    vibe_led_button(VB_K1 + i, 0xFF3D14, k_drums ? (kd_down[i] ? 1.0f : 0.25f) : k_page(i) ? 1.0f : 0.0f); }
  vibe_label(VB_OCT_DOWN, shift ? "FILL" : k_drums ? "REPEAT" : "< PRST"); vibe_label(VB_OCT_UP, shift ? "FX" : k_drums ? "FILL" : "PRST >");
  vibe_label(VB_ENTER, page == PG_MIDI ? "LEARN" : page == PG_TRACKS ? "STEP" : "");
  vibe_label(VB_LEFT, "REPEAT"); vibe_label(VB_REC, "REC"); vibe_label(VB_RIGHT, "FILL");
}

static void state_load(void);
void vibe_on_init(float sample_rate)
{
  SR = sample_rate > SR_MAX ? SR_MAX : sample_rate;
  choke_len = (int)(0.004f * SR);
  for (int k = 0; k < FFT_MAX / 2; k++) { double a = D_TAU * k / FFT_MAX; tw_c[k] = (float)d_cos(a); tw_s[k] = (float)d_sin(a); }
  kick_init();
  fx_init();
  for (int i = 0; i < K_COUNT; i++) { PARAMS[i] = KICK_SPECS[i]; GROUPS[i] = i < K_ATK ? "A · BODY" : i < K_CLICK ? "A · AMP" :
    i < K_TAIL ? "A · CLICK" : i < K_DRIVE ? "A · TAIL" : i < K_LOWCUT ? "A · DRIVE" : "A · OUT"; }
  for (int i = K_COUNT; i < P_COUNT; i++) { PARAMS[i] = MORE[i - K_COUNT]; GROUPS[i] = i <= P_RELEASE ? "B · RUMBLE" :
    i <= P_CDEC ? "B · DRUMS" : i <= P_VOLUME ? "B · SIDE" : i <= P_LV3 ? "B · SEQ" : i <= P_LN3 ? "C · MIDI" : "D · PERFORM"; }
  vibe_notes(VIBE_NOTES | VIBE_NOTES_OWN_OCTAVE);               /* OCT- / OCT+ are the presets' */
  vibe_params(PARAMS, P_COUNT);
  vibe_param_groups(GROUPS);
  vibe_request(VIBE_REQ_AUDIO_INPUT);
  vibe_play_keys(0);                                            /* SHIFT + K1-K6 are the scenes, not the host's PLAY KEYS (SDK 28) */
  vf_mode(VF_ON_HOLD);                                          /* DATA is the preset's: FOCUS with ENTER / DATA held 0.6 s */
  vf_clicks(1);                                                 /* a click on a value edits it, on a soft key presses it (SDK 18) */
  float p[K_COUNT];
  kick_preset_apply(0, p);                                       /* EXHALE */
  for (int k = 0; k < K_COUNT; k++) vibe_param_set(k, p[k]);
  for (int l = 0; l < LANES; l++) for (int i = 0; i < BOOK_N[l]; i++) for (int k = 0; k < 16; k++) book_val[l][i][k] = step_val(BOOK[l][i].s[k]);
  for (int l = 0; l < LANES; l++) load_pattern(l, 0);
  state_load();                                                  /* what was kept, over the defaults */
  /* ready before the first hit: kick and rumble */
  for (int i = 0; i < K_COUNT; i++) kp[i] = P(i);
  kick_len_c[0] = render_kick(kp, SR, kick_buf[0]); kick_len_pub[0] = kick_len_c[0];
  make_rumble(0, kick_buf[0], kick_len_c[0]); rmb_len_pub[0] = rmb_len_c[0];
  cur_kick = 0; cur_rmb = 0; kick_done = kick_ver; rmb_ver = kick_ver; rmb_bpm = RJ.bpm; rmb_duck = RJ.duck; rmb_rel = RJ.rel; rmb_tone = RJ.tone;
  picture(0);
  labels();
}

static const char *const HELP[] = {          /* short: the overview cuts each value at ~17 characters */
  "PADS", "16 steps x X o off",
  "SHIFT + PADS", "16 FX, held (2x: latch)",
  "F1-F4", "lane",
  "SHIFT + F1-F4", "mute, next bar",
  "DATA turn, push / F5", "pattern, next bar",
  "SHIFT+F5 / F5 1 s", "back / clear",
  "B / F6 / - +", "kick preset",
  "KEYS", "C kick D/E clap",
  "SHIFT + KEY", "kick tuned to it",
  "- (K1-K6 DRUMS)", "note repeat",
  "REC / SHIFT+REC", "overdub / undo lane",
  "SHIFT + -", "fill (tap / hold)",
  "SHIFT + K1-K6", "scene (hold 1 s: store)",
  "K1-K6/SHIFT+RET", "pages / drums",
  "SHIFT on SEQ", "quantize, lane length",
  "K6 / again", "steps, SEQ, MIDI",
  "TRACKS A/B/1-4", "step, val, lanes",
  "SHIFT + A / B / +", "FX, amount, play",
  "DATA PRESSED", "learn / step",
  "ENCODERS 1-4", "the page's values",
  "ENCODER A", "lane (as F1-F4)",
  "SHIFT on RUMBLE", "4: duck release",
  "PLAY / STOP", "the sequencer",
  "IN 1+2", "ducked by the kick",
  "TAP", "step, lane, page" };

static int sel_param(int slot)
{
  if (page == PG_SEQ && shift) return slot == 0 ? P_QUANT : slot == 1 ? P_QSTR : slot == 2 ? P_LEN0 + lane : -1;   /* SHIFT layers */
  if (page == PG_RUMBLE && shift && slot == 3) return P_RELEASE;  /* the duck's release, beside the duck (was encoder B) */
  int p = MAP[page][slot]; if (page == PG_SEQ && slot == 3) p = P_LV0 + lane; return p;
}

/* TRACKS: a step's value as a ladder – off, ghost, hit, accent */
static const float LADDER[4] = { 0.0f, 0.42f, 0.8f, 1.0f };
static const char *const LADDER_NAME[4] = { "OFF", "GHOST", "HIT", "ACCENT" };
static int rung(float v) { if (v < 0) v = -v; return v == 0 ? 0 : v < 0.55f ? 1 : v < 0.95f ? 2 : 3; }
static void step_set(int l, int k, int i)                /* (stopped: it is heard, as on the pads) */
{
  if (i < 0) i = 0; if (i > 3) i = 3;
  if (i == rung(pat[l][k])) return;
  pat[l][k] = LADDER[i];
  if (!running_c && i) queue_hit(l, LADDER[i], 0);
}
static int detents(int id, float v)                      /* whole detents, an accumulator per encoder; a turn back starts anew */
{
  static float acc[VE_COUNT];
  if (id >= VE_COUNT) return 0;
  if (acc[id] * v < 0) acc[id] = 0;
  acc[id] += v;
  int n = (int)acc[id]; acc[id] -= (float)n;
  return n;
}
static int q_book[LANES]; static void queue_pattern(int l, int i);   /* (below, with the scenes) */
/* DATA browsing: the pattern turned to, not taken yet (-1: none) – a press takes it; another lane or 6 s untouched drop it */
static int pick = -1, pick_lane; static uint64_t pick_t;
static int pick_now(void)
{
  if (pick >= 0 && (pick_lane != lane || vibe_frames() - pick_t > (uint64_t)(SR * 6))) pick = -1;
  return pick;
}
/* 1 = taken – as the UI guide has it: A the lane (the track), B the kick preset (the sound), DATA the lane's pattern
 * from the book (on the next bar, as F5) · SHIFT + A / B the FX picked, its amount · on TRACKS A the step, B its value
 * and 1-4 the four lanes on it */
static int encoder_box(int id, float v)
{
  if (id == VE_DATA) {                                   /* turning browses the book, a press (VB_DATA_PUSH) takes it */
    int n = help ? 0 : detents(id, v);
    if (n) { int b = BOOK_N[lane], at = pick_now() >= 0 ? pick : q_book[lane] >= 0 ? q_book[lane] : book_at[lane];
      pick = ((at + n) % b + b) % b; pick_lane = lane; pick_t = vibe_frames(); }
    return 1;
  }
  if (shift && id == VE_A) { fx_cur = (((fx_cur + detents(id, v)) % FX_N) + FX_N) % FX_N; return 1; }
  if (shift && id == VE_B) { fx_amt = vd_clamp(fx_amt + v * 0.05f, 0.05f, 1.0f); if (fx_held >= 0) fx_vel[fx_held] = fx_amt; return 1; }
  if (page != PG_TRACKS) {
    if (id == VE_A) { int n = detents(id, v); if (n) lane = ((lane + n) % LANES + LANES) % LANES; return 1; }
    if (id == VE_B) { int n = detents(id, v); if (n) { set_preset(preset + n); if (!running_c) queue_hit(L_KICK, 1.0f, 0); } return 1; }
    return 0;
  }
  if (id == VE_A) tcur = (((tcur + detents(id, v)) % 16) + 16) % 16;
  else if (id == VE_B || id <= VE_4) { int l = id == VE_B ? lane : id - VE_1, n = detents(id, v); if (n) step_set(l, tcur, rung(pat[l][tcur]) + n); }
  return 1;
}

static void encoder(int id, float v)
{
  if (encoder_box(id, v)) return;
  int p = id <= VE_4 ? sel_param(id) : -1;
  if (p < 0) return;
  const vibe_param *d = &PARAMS[p];
  if (d->steps) {
    static float acc; acc += v;
    if (acc >= 1 || acc <= -1) { int nv = (int)(P(p) + 0.5f) + (acc > 0 ? 1 : -1); acc = 0;
      if (nv < 0) nv = 0; if (nv >= d->steps) nv = d->steps - 1; vibe_param_set(p, (float)nv); }
  } else {
    float span = d->max - d->min;
    int logish = p == K_FROM || p == K_SWEEP || p == K_DECAY || p == K_CTONE || p == K_TDEC || p == K_FOCUS || p == K_POST;
    if (logish) { float x = P(p) * vd_exp2(v * 0.04f); vibe_param_set(p, vd_clamp(x, d->min, d->max)); }
    else vibe_param_set(p, vd_clamp(P(p) + v * span / (p == K_TUNE ? 120.0f : 60.0f), d->min, d->max));
  }
  if (p < K_COUNT) kick_changed();
}

static int q_book[LANES] = { -1, -1, -1, -1 };   /* q_book: the entry waiting for the bar, -1 none */
/* scenes: what a scene keeps – the steps, mutes, lengths, the book entries, the preset and the sound's values */
typedef struct { int used, preset, mute[LANES], len[LANES], book[LANES]; float pat[LANES][16], snd[P_COUNT]; } scene_t;
static scene_t scenes[SCENES];
static int scn_cur = -1, scn_wait = -1, scn_key = -1;   /* the scene playing, the one waiting for the bar, a K held */
static uint64_t scn_t, scn_flash_t; static int scn_flash = -1;
static int snd_param(int i) { return i < K_COUNT || (i >= P_RLEVEL && i <= P_CDEC) || i == P_SWING || (i >= P_LV0 && i <= P_LV3); }
static void scene_store(int i)
{
  scene_t *c = &scenes[i];
  c->used = 1; c->preset = preset;
  for (int l = 0; l < LANES; l++) { c->mute[l] = mute_req[l]; c->len[l] = PI_(P_LEN0 + l) + 1; c->book[l] = book_at[l];
    for (int k = 0; k < 16; k++) c->pat[l][k] = pat[l][k]; }
  for (int p = 0; p < P_COUNT; p++) c->snd[p] = P(p);
  scn_cur = i; scn_flash = i; scn_flash_t = vibe_frames();
}
static void scene_sound(int i)                       /* the values, the preset; the kick is made again */
{
  scene_t *c = &scenes[i];
  preset = c->preset;
  for (int p = 0; p < P_COUNT; p++) if (snd_param(p)) vibe_param_set(p, c->snd[p]);
  for (int l = 0; l < LANES; l++) { vibe_param_set(P_LEN0 + l, (float)(c->len[l] - 1)); mute_req[l] = c->mute[l]; book_at[l] = c->book[l]; q_book[l] = -1; q_done[l] = q_seq[l]; }
  kick_changed();
}
static int seq_on(void) { const vibe_transport_info *t = vibe_transport(); return running_c || (t->has && t->playing && t->bpm > 0.0f); }
static int pending(int l) { return q_book[l] >= 0 && q_seq[l] != q_done[l]; }
static void live_sync(void)                     /* a queued pattern the audio flow has applied becomes the current one */
{
  int on = seq_on();
  if (scn_wait >= 0 && scn_done == scn_seq) { scene_sound(scn_wait); scn_cur = scn_wait; scn_wait = -1; }
  for (int l = 0; l < LANES; l++) {
    if (q_book[l] >= 0 && (q_seq[l] == q_done[l] || !on)) { if (!on) load_pattern(l, q_book[l]); book_at[l] = q_book[l]; q_book[l] = -1; q_done[l] = q_seq[l]; }
    if (!on) mute_act[l] = mute_req[l];                          /* stopped: nothing waits for a bar */
  }
}
static void queue_pattern(int l, int i)
{
  if (!seq_on()) { load_pattern(l, i); q_book[l] = -1; q_done[l] = q_seq[l]; return; }
  q_book[l] = i; q_idx[l] = i;
  VIBE_RELEASE();
  q_seq[l] = q_seq[l] + 1;
}
static void scene_recall(int i)
{
  scene_t *c = &scenes[i];
  for (int l = 0; l < LANES; l++) { scn_mute[l] = c->mute[l]; scn_len[l] = c->len[l]; for (int k = 0; k < 16; k++) scn_pat[l][k] = c->pat[l][k]; }
  if (!seq_on()) {                                   /* stopped: at once */
    for (int l = 0; l < LANES; l++) { for (int k = 0; k < 16; k++) pat[l][k] = c->pat[l][k]; mute_act[l] = c->mute[l]; }
    scene_sound(i); scn_cur = i; scn_wait = -1; scn_done = scn_seq;
    return;
  }
  scn_wait = i;
  VIBE_RELEASE();
  scn_seq = scn_seq + 1;
}
static void toggle_mute(int l)
{
  mute_req[l] = !mute_req[l];
  if (!seq_on()) mute_act[l] = mute_req[l];
}
/* ---- the state file: state.bin --------------------------------------------------------------------------------
   "KRCH", version, the number of values, then per value the hash of its id and the value (so a later version that adds
   values still reads it), preset, the scene playing, the steps, book entries and mutes, then the six scenes (their
   values in the order of the table). All little-endian 32-bit words. */
#define ST_WORDS 4096
static uint32_t st_buf[ST_WORDS];
static uint32_t st_saved, st_seen; static uint64_t st_t;     /* the hash written, the hash last seen, when it changed */
static uint32_t fnv(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
static uint32_t fbits(float f) { union { float f; uint32_t u; } x; x.f = f; return x.u; }
static float bitsf(uint32_t u) { union { float f; uint32_t u; } x; x.u = u; return x.f; }
static int state_pack(void)
{
  uint32_t *w = st_buf; int n = 0;
  w[n++] = 0x4843524Bu; w[n++] = 1; w[n++] = P_COUNT;
  for (int p = 0; p < P_COUNT; p++) { w[n++] = fnv(PARAMS[p].id); w[n++] = fbits(P(p)); }
  w[n++] = (uint32_t)preset; w[n++] = (uint32_t)scn_cur;
  for (int l = 0; l < LANES; l++) { for (int k = 0; k < 16; k++) w[n++] = fbits(pat[l][k]); w[n++] = (uint32_t)book_at[l]; w[n++] = (uint32_t)mute_req[l]; }
  for (int i = 0; i < SCENES; i++) {
    scene_t *c = &scenes[i];
    w[n++] = (uint32_t)c->used; w[n++] = (uint32_t)c->preset;
    for (int l = 0; l < LANES; l++) { w[n++] = (uint32_t)c->mute[l]; w[n++] = (uint32_t)c->len[l]; w[n++] = (uint32_t)c->book[l];
      for (int k = 0; k < 16; k++) w[n++] = fbits(c->pat[l][k]); }
    for (int p = 0; p < P_COUNT; p++) w[n++] = fbits(c->snd[p]);
  }
  return n;
}
static uint32_t state_hash(int n) { uint32_t h = 2166136261u; for (int i = 0; i < n; i++) { h ^= st_buf[i]; h *= 16777619u; } return h; }
static void state_save(void)
{
  int n = state_pack();
  if (vibe_store_write("state.bin", st_buf, n * 4) == 0) st_saved = st_seen = state_hash(n);
}
static void state_load(void)
{
  int bytes = vibe_store_read("state.bin", st_buf, sizeof st_buf), n = bytes / 4, r = 3;
  if (n < 3 || st_buf[0] != 0x4843524Bu || st_buf[1] != 1) return;
  int np = (int)st_buf[2];
  if (np <= 0 || np > VIBE_MAX_PARAMS || n < 3 + 2 * np + 2) return;
  int map[VIBE_MAX_PARAMS];                                  /* the file's value j is our parameter map[j] (-1: gone) */
  for (int j = 0; j < np; j++) {
    uint32_t h = st_buf[r++]; float v = bitsf(st_buf[r++]); map[j] = -1;
    for (int p = 0; p < P_COUNT; p++) if (fnv(PARAMS[p].id) == h) { map[j] = p; if (v == v) vibe_param_set(p, vd_clamp(v, PARAMS[p].min, PARAMS[p].max)); break; }
  }
  int pr = (int)st_buf[r++]; preset = pr >= 0 && pr < NKP ? pr : 0;
  int sc = (int)st_buf[r++]; scn_cur = sc >= -1 && sc < SCENES ? sc : -1;
  if (n < r + LANES * 18) return;
  for (int l = 0; l < LANES; l++) {
    for (int k = 0; k < 16; k++) { float v = bitsf(st_buf[r++]); pat[l][k] = v >= -1.0f && v <= 1.0f ? v : 0.0f; }
    int b = (int)st_buf[r++]; book_at[l] = b >= 0 && b < BOOK_N[l] ? b : 0;
    mute_req[l] = mute_act[l] = st_buf[r++] != 0;
  }
  int per = 2 + LANES * 19 + np;
  for (int i = 0; i < SCENES && n >= r + per; i++) {
    scene_t *c = &scenes[i];
    c->used = st_buf[r++] != 0; int cp = (int)st_buf[r++]; c->preset = cp >= 0 && cp < NKP ? cp : 0;
    for (int l = 0; l < LANES; l++) {
      c->mute[l] = st_buf[r++] != 0; int ln = (int)st_buf[r++]; c->len[l] = ln >= 1 && ln <= 16 ? ln : 16;
      int b = (int)st_buf[r++]; c->book[l] = b >= 0 && b < BOOK_N[l] ? b : 0;
      for (int k = 0; k < 16; k++) { float v = bitsf(st_buf[r++]); c->pat[l][k] = v >= -1.0f && v <= 1.0f ? v : 0.0f; }
    }
    for (int p = 0; p < P_COUNT; p++) c->snd[p] = P(p);              /* (a value the file lacks: as now) */
    for (int j = 0; j < np; j++) { float v = bitsf(st_buf[r++]); if (map[j] >= 0 && v == v) c->snd[map[j]] = v; }
  }
  st_saved = st_seen = state_hash(state_pack());
}
/* autosave: 1.5 s after the last change (looked at twice a second, from the control flow) */
static void state_auto(void)
{
  static uint64_t last; uint64_t now = vibe_frames();
  if (now - last < (uint64_t)(SR * 0.5f)) return;
  last = now;
  uint32_t h = state_hash(state_pack());
  if (h != st_seen) { st_seen = h; st_t = now; return; }
  if (h != st_saved && now - st_t >= (uint64_t)(SR * 1.5f)) state_save();
}

/* the performance, control side */
static int fx_pad[16], fx_latch[16];                 /* the pad holds its FX / it stays on after the release */
static uint64_t fx_tap[16];
static uint32_t fx_count;
static int8_t key_held[128];                          /* a key's lane + 1 while it is down (note repeat), 0 none */
static uint64_t nr_t, fh_t;
static void fx_press(int i, float v)
{
  uint64_t now = vibe_frames();
  if (fx_latch[i]) { fx_latch[i] = 0; fx_on[i] = 0; fx_pad[i] = 0; return; }    /* a tap ends a latched FX */
  fx_vel[i] = v > 0 ? v : 0.8f; fx_seq[i] = ++fx_count;
  VIBE_RELEASE();
  fx_on[i] = 1; fx_pad[i] = 1;
  if (now - fx_tap[i] < (uint64_t)(SR * 0.3f)) fx_latch[i] = 1;                    /* the second tap: latched */
  fx_tap[i] = now;
}
static void fx_release(int i) { fx_pad[i] = 0; if (!fx_latch[i]) fx_on[i] = 0; }
static void tune_to(int note)                         /* the kick's body on this note, between 36 and 72 Hz */
{
  int n = 24 + note % 12;
  if (vd_mtof((float)n) < 36.0f) n += 12;
  vibe_param_set(K_TUNE, vd_clamp(vd_mtof((float)n), PARAMS[K_TUNE].min, PARAMS[K_TUNE].max));
  kick_changed();
}

/* a pad, or a step tapped: off, hit, accent, ghost, off */
static void step_cycle(int l, int k)
{
  float v = pat[l][k];
  pat[l][k] = v == 0 ? 0.8f : v == 0.8f ? 1.0f : v == 1.0f ? 0.42f : 0.0f;
  if (!running_c && pat[l][k] > 0) queue_hit(l, pat[l][k], 0);
}

/* touch: the firmware's own zones, before FOCUS takes a click (the knob columns, y 40-282, send a plain tap as DOWN + UP
 * when it is let go; a drag there turns the encoder and never arrives). Where draw() put them: */
static int16_t tab_x[6];
static int touch(const vibe_event *e)
{
  if (e->id != VIBE_TOUCH_DOWN || help) return 0;
  int x = VIBE_TOUCH_X(e), y = VIBE_TOUCH_Y(e);
  if (y < 32) {                                                  /* a page's name at the top: its K key (seamless zones, */
    int i = -1;                                                  /* from just before a name to just before the next) */
    for (int j = 0; j < 6; j++) if (x >= tab_x[j] - 5) i = j;
    if (i < 0) return 0;
    vibe_event k = { VIBE_EV_BUTTON, (uint8_t)(VB_K1 + i), 1, { 0, 0, 0 }, 0 };
    vibe_on_event(&k); k.down = 0; vibe_on_event(&k); return 1;
  }
  if (shift || page == PG_MIDI || y < 118 || y >= 218) return 0;  /* (SHIFT: the FX and scenes are drawn there) */
  int l = (y - 118) / 25;
  if (x >= 12 && x < 66) { lane = l; return 1; }                 /* a lane's name: the lane, as F1-F4 */
  for (int k = 0; k < 16; k++) {                                 /* a step: as its pad, and the lane with it */
    int x0 = 70 + k * 25 + (k / 4) * 4;
    if (x >= x0 - 2 && x < x0 + 23) { lane = l; if (page == PG_TRACKS) tcur = k; step_cycle(l, k); return 1; }
  }
  return 0;
}

void vibe_on_event(const vibe_event *e)
{
  if (e->type == VIBE_EV_TOUCH && touch(e)) { service(); return; }
  int fid, fr = vf_event(e, &fid);
  if (fr != VF_NO) { service(); return; }
  switch (e->type) {
  case VIBE_EV_BUTTON:
    if (e->id == VB_SHIFT) { shift = e->down; labels(); break; }
    if (e->id >= VB_K1 && e->id <= VB_K6 && (e->down ? shift : scn_key == e->id - VB_K1)) {   /* SHIFT + K: a scene */
      int i = e->id - VB_K1;
      if (e->down) { scn_key = i; scn_t = vibe_frames(); break; }
      scn_key = -1;
      if (!scenes[i].used || vibe_frames() - scn_t >= (uint64_t)SR) scene_store(i);   /* empty or held 1 s: store */
      else scene_recall(i);
      break;
    }
    { int pk = e->id == VB_LEFT ? 0 : e->id == VB_RIGHT ? 1 : e->id == VB_OCT_DOWN ? 2 : e->id == VB_OCT_UP ? 3 : -1;   /* FX, fill, note repeat: */
      if (pk >= 0 && (e->down ? perf_role(pk) : perf_was[pk])) {                                  /* what a key began it ends, whatever SHIFT does */
        int role = e->down ? perf_role(pk) : perf_was[pk];
        perf_was[pk] = e->down ? role : 0;
        if (role == PK_FX) {                                        /* the FX picked, while held (twice: latched) */
          if (e->down) { if (fx_held < 0) { fx_held = fx_cur; fx_press(fx_cur, fx_amt); } else perf_was[pk] = 0; }
          else { fx_release(fx_held); fx_held = -1; }
        } else if (role == PK_FILL) {                               /* held = while held, tapped = the next half bar */
          if (e->down) { fill_hold = 1; fh_t = vibe_frames(); }
          else { fill_hold = 0; if (vibe_frames() - fh_t < (uint64_t)(SR * 0.25f)) fill_tap = fill_tap + 1; }
        } else {                                                    /* note repeat: a tap switches it, held it is momentary */
          if (e->down) { if (nr_on) { nr_on = 0; nr_t = 0; } else { nr_on = 1; nr_t = vibe_frames(); } }
          else if (nr_t && vibe_frames() - nr_t > (uint64_t)(SR * 0.4f)) { nr_on = 0; nr_t = 0; }
        }
        break;
      } }
    if (e->id == VB_F5) {                                         /* let go: the next (SHIFT: the previous) entry, on the next bar; */
      if (e->down) { f5_lane = lane; f5_shift = shift; f5_t = vibe_frames(); break; }                     /* held 1 s: the lane empty */
      if (f5_lane < 0) break;
      int l = f5_lane, n = BOOK_N[l], at = q_book[l] >= 0 ? q_book[l] : book_at[l];
      queue_pattern(l, f5_held() ? n - 1 : (at + (f5_shift ? n - 1 : 1)) % n);                            /* (a book's last entry: "out") */
      f5_lane = -1;
      break;
    }
    if (e->id >= VB_K1 && e->id <= VB_K6 && (e->down ? k_drums : kd_down[e->id - VB_K1])) {   /* drum keys (a K let go after the mode: too) */
      int i = e->id - VB_K1, l = KD[i].lane;
      if (e->down && !kd_down[i]) { kd_down[i] = 1; nr_vel[l] = KD[i].vel; nr_held[l] = nr_held[l] + 1; queue_hit(l, KD[i].vel, QH_OUT | QH_REC | QH_Q); }
      else if (!e->down) { kd_down[i] = 0; if (nr_held[l] > 0) nr_held[l] = nr_held[l] - 1; }
      labels();
      break;
    }
    if (!e->down) break;
    if (e->id == VB_RETURN && shift) { k_drums = !k_drums; if (!k_drums) { nr_on = 0; nr_t = 0; } labels(); break; }   /* (the repeat goes with its key) */
    if (e->id == VB_REC) { if (shift) load_pattern(lane, book_at[lane]); else rec_on = !rec_on; break; }   /* SHIFT: the lane back to its book entry */
    if (e->id == VB_HOME) { help = !help; return; }
    if (e->id == VB_RETURN) { if (help) help = 0; else if (learn >= 0) learn = -1; else { page = PG_KICK; labels(); } return; }
    if (e->id >= VB_K1 && e->id <= VB_K6) {
      int pg = e->id - VB_K1;
      if (pg == PG_SEQ) {                                          /* K6: the steps first (UI guide), again: SEQ, MIDI, TRACKS; */
        pg = page == PG_TRACKS ? PG_SEQ : page == PG_SEQ ? PG_MIDI : page == PG_MIDI ? PG_TRACKS : k6_seq ? PG_SEQ : PG_TRACKS;
        k6_seq = pg == PG_SEQ;                                     /* from another page: back to SEQ, when that was the last one */
      }
      if (page != pg) learn = -1;
      page = pg; labels();
    }
    if (e->id == VB_OCT_DOWN || e->id == VB_OCT_UP) { set_preset(preset + (e->id == VB_OCT_UP ? 1 : -1)); if (!running_c) queue_hit(L_KICK, 1.0f, 0); }
    int use = (e->id == VB_ENTER || e->id == VB_DATA_PUSH) && !help;   /* (VF_ON_HOLD: a short press, when it is let go) */
    if (use && e->id == VB_DATA_PUSH && pick_now() >= 0) {        /* DATA turned to a pattern: the press takes it (next bar) */
      if (pick != book_at[lane] || q_book[lane] >= 0) queue_pattern(lane, pick);
      pick = -1; use = 0;
    }
    if (use && page == PG_TRACKS && !shift) step_set(lane, tcur, rung(pat[lane][tcur]) ? 0 : 2);
    if (use && page == PG_MIDI) {                    /* learn: the next note plays this lane, in and out */
      if (learn >= 0) learn = -1;
      else {
        int m = PI_(P_MMAP);
        if (m != MAP_LEARN) { float ln[LANES]; for (int l = 0; l < LANES; l++) ln[l] = P(P_LN0 + l);
          for (int l = 0; l < LANES; l++) vibe_param_set(P_LN0 + l, (float)out_note(m, l, ln)); vibe_param_set(P_MMAP, MAP_LEARN); }
        learn = lane;
      }
    }
    if (e->id >= VB_F1 && e->id <= VB_F4) { if (shift) toggle_mute(e->id - VB_F1); else lane = e->id - VB_F1; }
    if (e->id == VB_F6) { set_preset(preset + 1); if (!running_c) queue_hit(L_KICK, 1.0f, 0); }
    if (e->id == VB_PLAY) { if (!running_c) { start_seq = start_seq + 1; VIBE_RELEASE(); run_req = 1; running_c = 1; } else { run_req = 0; running_c = 0; } }
    if (e->id == VB_STOP) { run_req = 0; running_c = 0; }
    break;
  case VIBE_EV_PAD:
    if (e->id < 16 && e->down && shift) { fx_press(e->id, e->value); break; }
    if (e->id < 16 && !e->down && fx_pad[e->id]) { fx_release(e->id); break; }
    if (e->id < 16 && e->down) step_cycle(lane, e->id);
    break;
  case VIBE_EV_NOTE:
    if (e->midi[1] == VIBE_NOTE_KEYS && e->id < 128) {             /* the keys: SHIFT tunes the kick; held: note repeat */
      if (!e->down) { int l = key_held[e->id] - 1; if (l >= 0 && nr_held[l] > 0) nr_held[l] = nr_held[l] - 1; key_held[e->id] = 0; break; }
      if (shift) { tune_to(e->id); if (!running_c) queue_hit(L_KICK, 1.0f, 0); break; }
      if (learn < 0 && !key_held[e->id]) { int l = key_lane(e->id); nr_vel[l] = e->value > 0 ? e->value : 0.8f; nr_held[l] = nr_held[l] + 1; key_held[e->id] = (int8_t)(l + 1); }
    }
    if (e->down) {                                               /* from outside: by the map, on the In channel; the keys:
                                                                    by pitch class, and they go out as MIDI too */
      int ext = e->midi[1] == VIBE_NOTE_MIDI || e->midi[1] == VIBE_NOTE_HOST, ch = PI_(P_MINCH);
      if (ext && ch && e->midi[0] != ch - 1) break;
      float vel = e->value > 0 ? e->value : 0.8f;
      if (learn >= 0) { vibe_param_set(P_LN0 + learn, (float)e->id); queue_hit(learn, vel, 0); mi_t[learn] = vibe_frames(); learn = -1; break; }
      float ln[LANES]; for (int l = 0; l < LANES; l++) ln[l] = P(P_LN0 + l);
      int l = ext ? in_lane(PI_(P_MMAP), e->id, ln) : key_lane(e->id);
      if (l < 0) break;
      queue_hit(l, vel, (ext ? 0 : QH_OUT) | QH_REC | (e->midi[1] == VIBE_NOTE_HOST ? 0 : QH_Q));   /* (the DAW's notes are on time) */
      if (ext) mi_t[l] = vibe_frames();
    }
    break;
  case VIBE_EV_MIDI: {                                           /* Program Change = preset; CC 20-23 mute a lane (>= 64),
                                                                    CC 24-27 its pattern from the book (0..); next bar */
    int st = e->midi[0], ty = st & 0xF0, ch = PI_(P_MINCH);
    if (ch && (st & 15) != ch - 1) break;
    if (ty == 0xC0 && e->midi[1] < NKP) { set_preset(e->midi[1]); if (!running_c) queue_hit(L_KICK, 1.0f, 0); }
    if (ty == 0xB0 && e->midi[1] >= 20 && e->midi[1] <= 23) { int l = e->midi[1] - 20; if (mute_req[l] != (e->midi[2] >= 64)) toggle_mute(l); }
    if (ty == 0xB0 && e->midi[1] >= 24 && e->midi[1] <= 27) { int l = e->midi[1] - 24; if (e->midi[2] < BOOK_N[l]) queue_pattern(l, e->midi[2]); }
    break;
  }
  case VIBE_EV_ENCODER: encoder(e->id, e->value); break;
  case VIBE_EV_PARAM: if (e->id < K_COUNT) kick_changed(); break;
  case VIBE_EV_SAVE: state_save(); break;                        /* the host keeps the state now */
  default: break;
  }
  live_sync();
  service();
}

/* ---- the display ------------------------------------------------------------------------------------------------ */
static void val_text(int p, char *buf)
{
  const vibe_param *d = &PARAMS[p];
  float v = P(p);
  if (d->choices) { const char *s = d->choices[(int)(v + 0.5f)]; char *q2 = buf; while (*s) *q2++ = *s++; *q2 = 0; return; }
  if (d->max <= 1.0f && d->min >= 0.0f) { vg_itoa((int)(v * 100 + 0.5f), buf); return; }
  if (d->max <= 20.0f) { vg_ftoa(v, 1, buf); return; }
  vg_itoa((int)(v + (v < 0 ? -0.5f : 0.5f)), buf);
}

/* KRACHT's palette, shared with the page */
#define C_BG     0x09090A
#define C_PANEL  0x111113
#define C_RAISED 0x17171A
#define C_EDGE   0x24242A
#define C_EDGEHI 0x34343C
#define C_TEXT   0xD9D5CF
#define C_DIM    0x8B8780
#define C_MUTE   0x55534F
#define C_SIGNAL 0xFF3D14
#define C_HOT    0xFFB39C
#define C_WELL   0x050506

static void chevrons(int x, int y, int h, int n, uint32_t c)   /* >>> */
{
  for (int i = 0; i < n; i++) {
    float x0 = (float)(x + i * h * 0.75f);
    vg_line(x0, (float)y, x0 + h * 0.5f, (float)y + h * 0.5f, h * 0.22f, c);
    vg_line(x0 + h * 0.5f, (float)y + h * 0.5f, x0, (float)(y + h), h * 0.22f, c);
  }
}
static void stripes(int x, int y, int w, int h, uint32_t c)     /* hazard stripes //// */
{
  for (int i = 0; i + h <= w; i += 9) vg_line((float)(x + i), (float)(y + h), (float)(x + i + h), (float)y, 3.5f, c);
}
static void cross(int x, int y, uint32_t c) { vg_rect(x - 4, y, 9, 1, c); vg_rect(x, y - 4, 1, 9, c); }

static char *cat(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
static char *note_name(char *d, int n)                          /* 36 = C1 (as MPCs and most DAWs count) */
{
  static const char *const NN[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
  char b[8];
  d = cat(d, NN[n % 12]);
  return cat(d, vg_itoa(n / 12 - 2, b));
}
/* the MIDI page: in the step grid's place – per lane what plays it, what it sends, two lights */
static void midi_panel(int blink)
{
  static const char *const KRACHT_IN[LANES] = { "C (rest)", "F# G#", "A#", "D D# E" };
  static const char *const GM_IN[LANES] = { "B0 C1", "F#1 G#1", "A#1", "C#1-E1" };
  int map = PI_(P_MMAP), mode = PI_(P_MOUT), ich = PI_(P_MINCH);
  float ln[LANES]; for (int l = 0; l < LANES; l++) ln[l] = P(P_LN0 + l);
  uint64_t now = vibe_frames(), lit = (uint64_t)(SR * 0.12f);
  char b[32], *e;
  vg_text("LANE", 22, 117, VG_SMALL, C_MUTE, VG_LEFT);
  e = cat(b, ich ? "IN  CH " : "IN  "); cat(e, IN_CH[ich]);
  vg_text(b, 96, 117, VG_SMALL, C_MUTE, VG_LEFT);
  e = cat(b, "OUT  CH "); cat(e, IN_CH[PI_(P_MOUTCH) + 1]);
  vg_text(b, 236, 117, VG_SMALL, mode & 1 ? C_MUTE : C_EDGEHI, VG_LEFT);
  vg_text(mode & 2 ? "CLOCK OUT" : "CLOCK -", 466, 117, VG_SMALL, mode & 2 ? C_SIGNAL : C_EDGEHI, VG_RIGHT);
  for (int l = 0; l < LANES; l++) {
    int y = 136 + l * 20;
    vg_round(14, y - 2, 452, 18, 3, l == lane ? C_RAISED : C_PANEL);
    if (l == lane) vg_rect(14, y, 3, 14, C_SIGNAL);
    vg_text(LANE_NAME[l], 22, y + 1, VG_BOLD, l == lane ? C_TEXT : C_DIM, VG_LEFT);
    if (learn == l) vg_text(blink ? "> PLAY A NOTE" : "", 96, y + 1, VG_BOLD, C_SIGNAL, VG_LEFT);
    else {
      const char *in = map == MAP_KRACHT ? KRACHT_IN[l] : map == MAP_GM ? GM_IN[l] : 0;
      if (!in) { note_name(b, out_note(map, l, ln)); in = b; }
      vg_text(in, 96, y + 1, VG_BOLD, C_TEXT, VG_LEFT);
    }
    char o[12]; note_name(o, out_note(map, l, ln));
    vg_text(o, 236, y + 1, VG_BOLD, mode & 1 ? C_TEXT : C_EDGEHI, VG_LEFT);
    { char nb[8]; vg_text(vg_itoa(out_note(map, l, ln), nb), 290, y + 2, VG_SMALL, C_MUTE, VG_LEFT); }
    int in_on = now - mi_t[l] < lit && mi_t[l], out_on = now - mo_t[l] < lit && mo_t[l];
    vg_text("IN", 404, y + 2, VG_SMALL, in_on ? C_HOT : C_EDGEHI, VG_LEFT);
    vg_text("OUT", 430, y + 2, VG_SMALL, out_on ? C_SIGNAL : C_EDGEHI, VG_LEFT);
  }
  vg_text(learn >= 0 ? "DATA / RETURN: cancel" : "DATA learn  ·  PC preset  ·  CC 20-23 mute  ·  CC 24-27 pattern",
          240, 214, VG_SMALL, C_MUTE, VG_CENTER);
}

/* SHIFT held: the 16 FX in the step grid's place, laid out as the pads */
static void fx_panel(void)
{
  static const char *const ROW[4] = { "REPEAT", "PITCH", "FILTER", "THROW" };
  for (int r = 0; r < 4; r++) {
    int y = 118 + r * 23;
    vg_text(ROW[r], 22, y + 3, VG_SMALL, C_MUTE, VG_LEFT);
    for (int c = 0; c < 4; c++) {
      int i = r * 4 + c, x = 70 + c * 101, on = fx_on[i];
      vg_round(x, y, 97, 19, 3, on ? C_SIGNAL : C_RAISED);
      vg_text(FX_NAME[i], x + 48, y + 3, VG_SMALL, on ? C_BG : C_TEXT, VG_CENTER);
      if (i == fx_cur) { vg_frame(x - 1, y - 1, 99, 21, 1, C_TEXT); vg_rect(x, y + 20, (int)(97.0f * fx_amt), 2, C_HOT); }   /* A's: picked, its amount */
      if (fx_latch[i]) vg_rect(x + 4, y + 7, 4, 4, on ? C_BG : C_SIGNAL);    /* latched */
    }
  }
}
/* SHIFT held: the scenes on the line under the grid – stored ones lit, the playing one underlined */
static void scene_line(int blink)
{
  vg_text("SCENES", 22, 211, VG_SMALL, C_MUTE, VG_LEFT);
  for (int i = 0; i < SCENES; i++) {
    int x = 76 + i * 30, used = scenes[i].used, wait = i == scn_wait;
    char nb[4] = { (char)('1' + i), 0, 0, 0 };
    vg_round(x, 210, 24, 12, 2, used ? (wait && blink ? C_HOT : C_SIGNAL) : C_RAISED);
    vg_text(nb, x + 12, 210, VG_SMALL, used ? C_BG : C_MUTE, VG_CENTER);
    if (i == scn_cur) vg_rect(x + 2, 224, 20, 2, C_TEXT);
  }
  const char *msg = scn_key >= 0 ? (vibe_frames() - scn_t >= (uint64_t)SR || !scenes[scn_key].used ? "let go: STORE" : "hold 1 s: store")
                  : scn_flash >= 0 && vibe_frames() - scn_flash_t < (uint64_t)SR ? "STORED" : "K1-K6: recall · hold 1 s: store";
  vg_text(msg, 466, 211, VG_SMALL, scn_key >= 0 || scn_flash >= 0 ? C_SIGNAL : C_MUTE, VG_RIGHT);
}
/* what is on: REC, note repeat, the FX – one line under the grid */
static void perf_line(int blink)
{
  char b[96], *e = b; int any = 0; b[0] = 0;
  if (rec_on) { e = cat(e, "REC"); any = 1; }
  if (fill_on_pub) { e = cat(e, any ? "  ·  FILL" : "FILL"); any = 1; }
  if (scn_wait >= 0) { char nb[4] = { (char)('1' + scn_wait), 0, 0, 0 }; e = cat(e, any ? "  ·  > SCENE " : "> SCENE "); e = cat(e, nb); any = 1; }
  if (nr_on) { e = cat(e, any ? "  ·  NOTE REPEAT " : "NOTE REPEAT "); e = cat(e, NR_NAMES[PI_(P_NRATE) % 6]); any = 1; }
  for (int i = 0; i < FX_N; i++) if (fx_on[i] && e - b < 70) { e = cat(e, any ? "  ·  " : ""); e = cat(e, FX_NAME[i]); any = 1; }
  if (!any) return;
  if (rec_on) vg_round(14, 219, 6, 6, 3, blink ? C_SIGNAL : 0x3A1208);
  vg_text(b, 24, 217, VG_SMALL, C_SIGNAL, VG_LEFT);
}
/* under the encoders what A, B and DATA are (the UI guide's three: track, sound, pattern) */
/* fixed places, so nothing moves when a name gets longer: A x 15, B x 115, DATA x 245 (its name from 285, cut at 470) */
static void fit(char *d, const char *s, int w, int font)
{
  int n = 0; while (s[n] && n < 23) { d[n] = s[n]; n++; } d[n] = 0;
  while (n > 0 && vg_text_width(d, font) > w) d[--n] = 0;
}
static void abd_line(int blink)
{
  const int y = 263;
  char nm[24];
  int pk = pick_now(), w = q_book[lane] >= 0;
  vg_text("A", 15, y, VG_SMALL, C_MUTE, VG_LEFT);
  vg_text("B", 115, y, VG_SMALL, C_MUTE, VG_LEFT);
  if (page == PG_TRACKS) {                                       /* TRACKS: A the step, B its value on the lane */
    char b[24], nb[8]; char *e = cat(b, "STEP "); cat(e, vg_itoa(tcur + 1, nb));
    vg_text(b, 30, y, VG_SMALL, C_DIM, VG_LEFT);
    e = cat(b, LANE_NAME[lane]); e = cat(e, " "); cat(e, LADDER_NAME[rung(pat[lane][tcur])]);
    vg_text(b, 130, y, VG_SMALL, C_DIM, VG_LEFT);
  } else {
    vg_text(LANE_NAME[lane], 30, y, VG_SMALL, C_DIM, VG_LEFT);
    vg_text(PRESET_NAMES[preset], 130, y, VG_SMALL, C_DIM, VG_LEFT);
  }
  vg_text("DATA", 245, y, VG_SMALL, C_MUTE, VG_LEFT);
  if (pk >= 0) {                                                 /* browsing: the name in white, PUSH blinking at the end */
    fit(nm, BOOK[lane][pk].name, 140, VG_SMALL);
    vg_text(nm, 285, y, VG_SMALL, C_TEXT, VG_LEFT);
    vg_text("PUSH", 470, y, VG_SMALL, blink ? C_SIGNAL : C_MUTE, VG_RIGHT);
  } else {                                                       /* waiting for the bar: in signal, as F5's light */
    fit(nm, BOOK[lane][w ? q_book[lane] : book_at[lane]].name, 185, VG_SMALL);
    vg_text(nm, 285, y, VG_SMALL, w ? C_SIGNAL : C_DIM, VG_LEFT);
  }
}
/* TRACKS: the cursor over the four lanes (what A and B are: abd_line) */
static void tracks_cursor(void)
{
  int x = 70 + tcur * 25 + (tcur / 4) * 4;
  vg_frame(x - 2, 115, 25, 103, 1, C_TEXT);
  vg_frame(x - 2, 118 + lane * 25, 25, 24, 2, C_TEXT);           /* B's: the selected lane's */
}

/* where the encoders stand (SDK 29): a remote's knobs beside the display (the VIBE's iPad page) turn along. Said every
 * frame, as encoder_box() and the bars below read them: 1-4 the page's values (on TRACKS the four lanes' rungs), A the
 * lane / the step / the FX, B the preset / the step's rung / the FX amount, DATA the lane's pattern in the book. */
static void rings(void)
{
  for (int i = 0; i < 4; i++) {
    if (page == PG_TRACKS) { vibe_led_ring(VE_1 + i, rung(pat[i][tcur]) / 3.0f, 0); continue; }
    int p = sel_param(i);
    if (p < 0) continue;
    const vibe_param *d = &PARAMS[p];
    vibe_led_ring(VE_1 + i, vd_clamp((P(p) - d->min) / (d->max - d->min), 0, 1), d->min < 0 && d->max > 0);
  }
  if (shift) {
    vibe_led_ring(VE_A, FX_N > 1 ? (float)fx_cur / (FX_N - 1) : 0, 0);
    vibe_led_ring(VE_B, (fx_amt - 0.05f) / 0.95f, 0);
  } else if (page == PG_TRACKS) {
    vibe_led_ring(VE_A, tcur / 15.0f, 0);
    vibe_led_ring(VE_B, rung(pat[lane][tcur]) / 3.0f, 0);
  } else {
    vibe_led_ring(VE_A, (float)lane / (LANES - 1), 0);
    vibe_led_ring(VE_B, NKP > 1 ? (float)preset / (NKP - 1) : 0, 0);
  }
  int at = pick_now() >= 0 ? pick : q_book[lane] >= 0 ? q_book[lane] : book_at[lane];
  vibe_led_ring(VE_DATA, BOOK_N[lane] > 1 ? (float)at / (BOOK_N[lane] - 1) : 0, 0);
}

void vibe_on_draw(uint16_t *fb)
{
  (void)fb;
  service();
  live_sync();
  state_auto();
  if (help) { vg_controls("KRACHT", HELP, sizeof HELP / sizeof HELP[0] / 2); return; }
  char buf[24];
  const vibe_transport_info *tp = vibe_transport();
  int host = tp->has && tp->playing;
  vg_clear(C_BG);

  /* header: the wordmark, the pages */
  vg_text("KRACHT", 14, 3, VG_BIG, C_TEXT, VG_LEFT);
  vg_text("HARD TECHNO", 108, 4, VG_BOLD, C_SIGNAL, VG_LEFT);
  vg_text("DRUM MACHINE", 108, 17, VG_SMALL, C_MUTE, VG_LEFT);
  { const char *tab[6]; for (int i = 0; i < 6; i++) tab[i] = k_drums ? KD[i].name : PAGE_NAME[k_page(i) ? page : i];   /* K6: SEQ, MIDI or TRACKS */
    int w = 0, gap = 9; for (int i = 0; i < 6; i++) w += vg_text_width(tab[i], VG_SMALL);
    while (gap > 3 && 470 - w - 6 * gap < 206) gap--;             /* (a wide name behind K6: closer together) */
    int x = 470 - w - 6 * gap;
    for (int i = 0; i < 6; i++) {
      int on = k_drums ? kd_down[i] : k_page(i);
      int tw = vg_text(tab[i], x, 9, VG_SMALL, on ? C_TEXT : C_MUTE, VG_LEFT);
      tab_x[i] = (int16_t)x;                                     /* (for a tap) */
      if (on) vg_rect(x, 26, tw, 2, C_SIGNAL);
      x += tw + gap;
    } }
  vg_rect(0, 31, 480, 1, C_EDGE);
  if (k_drums) vg_rect(0, 0, 480, 2, C_SIGNAL);                 /* the line along the top: the K keys play, as in the host's PLAY KEYS */

  /* the plate: preset, tempo, the kick's first 600 ms – black on signal */
  int px = 14, py = 38, pw = 282, ph = 74;
  vg_round(px, py, pw, ph, 4, C_SIGNAL);
  vg_text(PRESET_NAMES[preset], px + 10, py + 5, VG_BIG, C_BG, VG_LEFT);
  { char bb[16], *q2 = bb; const char *u = vg_itoa((int)((host ? tp->bpm : P(P_TEMPO)) + 0.5f), buf);
    while (*u) *q2++ = *u++; u = host ? " BPM DAW" : " BPM"; while (*u) *q2++ = *u++; *q2 = 0;
    vg_text(bb, px + pw - 10, py + 7, VG_BOLD, C_BG, VG_RIGHT); }
  chevrons(px + pw - 100, py + 9, 12, 3, C_BG);
  for (int x = 0; x < 200; x++) {
    int h = (int)(wave[x] * 18.0f);
    vg_rect(px + 10 + x, py + 52 - h, 1, 2 * h + 1, C_BG);
  }
  stripes(px + pw - 62, py + ph - 22, 54, 14, 0x7A1A08);

  /* the big number: the page */
  buf[0] = '0'; buf[1] = (char)('1' + page); buf[2] = 0;
  vg_text(buf, 304, 36, VG_LOGO, C_TEXT, VG_LEFT);
  /* meters, numbered */
  const char *mn[4] = { "RUMBLE", "DUCK", "IN", "OUT" };
  float mv[4] = { rlev_pub * 2.0f, duck_pub, in_pub * 1.25f, out_pub };
  for (int i = 0; i < 4; i++) {
    int y = 40 + i * 18, x = 384;
    char nb[4] = { '0', (char)('1' + i), 0, 0 };
    vg_text(nb, x, y - 2, VG_SMALL, C_MUTE, VG_LEFT);
    vg_text(mn[i], x + 16, y, VG_SMALL, C_DIM, VG_LEFT);
    vg_rect(x + 70, y + 6, 18, 5, C_EDGE);
    vg_rect(x + 70, y + 6, (int)(18 * vd_clamp(mv[i], 0, 1)), 5, i == 3 && out_pub > 0.98f ? C_HOT : C_SIGNAL);
  }

  /* the steps: raised keys, the signal where they play */
  int32_t sp = running_c || host ? step_pub : -1;
  int lstep[LANES]; for (int l = 0; l < LANES; l++) lstep[l] = sp >= 0 ? (int)(sp % (PI_(P_LEN0 + l) + 1)) : -1;
  int blink = (int)(vibe_frames() / (uint64_t)(SR * 0.18f)) & 1;
  int pk = pick_now();
  if (shift) fx_panel();
  else if (page == PG_MIDI) midi_panel(blink);
  else for (int l = 0; l < LANES; l++) {
    int y = 120 + l * 25;
    int mu = mute_act[l], wait = mute_req[l] != mute_act[l];
    if (l == lane) vg_rect(14, y + 2, 3, 16, C_SIGNAL);
    vg_text(LANE_NAME[l], 22, y + 2, VG_BOLD, mu ? C_EDGEHI : l == lane ? C_TEXT : C_MUTE, VG_LEFT);
    if ((mu && !wait) || (wait && blink)) vg_rect(20, y + 9, 40, 2, C_SIGNAL);   /* struck through: muted (blinking: on the next bar) */
    int len = PI_(P_LEN0 + l) + 1, st = lstep[l];
    int prev = l == lane && pk >= 0;                              /* DATA browsing: the lane shows the pattern turned to, in white */
    if (prev) vg_frame(68, y - 2, 412, 24, 1, C_TEXT);
    for (int k = 0; k < 16; k++) {
      float v = prev ? book_val[l][pk][k] : pat[l][k]; int maybe = v < 0; if (maybe) v = -v;
      int x = 70 + k * 25 + (k / 4) * 4;
      if (k >= len) { vg_frame(x, y, 21, 20, 1, C_RAISED); continue; }   /* past the lane's length */
      vg_round(x, y, 21, 20, 3, k == st ? C_EDGEHI : C_RAISED);
      if (v > 0) {
        uint32_t c = prev ? (v >= 0.95f ? 0xF2ECE6 : v >= 0.6f ? 0xA8A09A : 0x5A5450)
                   : mu ? (v >= 0.6f ? 0x4A1A0C : 0x2E120A) : v >= 0.95f ? C_SIGNAL : v >= 0.6f ? 0xC22E10 : 0x6E2010;
        if (maybe) { vg_frame(x + 3, y + 3, 15, 14, 2, prev ? 0xF2ECE6 : C_SIGNAL); }
        else vg_round(x + 2, y + 2, 17, 16, 2, c);
      }
      if (k == st) vg_rect(x + 3, y - 3, 15, 2, C_TEXT);
    }
    if (len < 16) { char nb[4]; vg_text(vg_itoa(len, nb), 66, y + 5, VG_SMALL, C_SIGNAL, VG_RIGHT); }   /* the length, by the name */
  }
  if (shift) scene_line(blink);
  else if (page != PG_MIDI) { perf_line(blink); if (page == PG_TRACKS) tracks_cursor(); }
  if (!shift) abd_line(blink);
  cross(6, 228, C_SIGNAL); cross(473, 228, C_SIGNAL);
  vg_rect(0, 228, 480, 1, C_EDGE);

  /* the page's encoders: tiny number, name, value, a signal bar */
  for (int i = 0; i < 4; i++) {
    int p = sel_param(i);
    int x = 15 + i * 115;                                         /* the house layout's columns: x 10-470, 115 px each */
    char nb[4] = { '0', (char)('1' + i), 0, 0 };
    vg_text(nb, x, 233, VG_SMALL, C_MUTE, VG_LEFT);
    if (page == PG_TRACKS) {                                      /* the four lanes on the cursor's step */
      int g = rung(pat[i][tcur]);
      vg_text(LANE_NAME[i], x + 16, 236, VG_SMALL, C_DIM, VG_LEFT);
      vg_text(LADDER_NAME[g], x + 104, 236, VG_BOLD, g ? C_TEXT : C_MUTE, VG_RIGHT);
      vg_rect(x, 256, 104, 4, C_EDGE);
      vg_rect(x, 256, 104 * g / 3, 4, C_SIGNAL);
      continue;
    }
    if (p < 0) continue;
    const vibe_param *d = &PARAMS[p];
    float t = (P(p) - d->min) / (d->max - d->min);
    vg_text(d->name, x + 16, 236, VG_SMALL, C_DIM, VG_LEFT);
    val_text(p, buf);
    vg_text(buf, x + 104, 236, VG_BOLD, C_TEXT, VG_RIGHT);
    vg_rect(x, 256, 104, 4, C_EDGE);
    vg_rect(x, 256, (int)(104 * vd_clamp(t, 0, 1)), 4, C_SIGNAL);
  }
  /* soft keys: black keys, a red light over the chosen one */
  static const char *const F[6] = { "KICK", "HAT", "OPEN", "CLAP", "PATTERN", "PRESET" };
  for (int i = 0; i < 6; i++) {
    int x = i * 80, on = i < 4 && i == lane;
    vg_rect(x + 24, 279, 32, 3, on ? C_SIGNAL : 0x3A1208);
    vg_round(x + 4, 286, 72, 30, 4, C_EDGE);
    vg_round(x + 5, 287, 70, 28, 3, on ? C_RAISED : C_PANEL);
    if (i == 4) {                                               /* PATTERN: one word as the others (the name: abd_line) */
      int w = q_book[lane] >= 0, hold = f5_lane >= 0 && vibe_frames() - f5_t > (uint64_t)(SR * 0.3f);
      const char *u = hold ? (f5_held() ? "LET GO" : "HOLD 1 S") : "PATTERN";
      if (hold) w = f5_held();
      if (w) vg_rect(x + 24, 279, 32, 3, blink ? C_SIGNAL : 0x3A1208);   /* waiting for the bar (or: let go to clear) */
      int f = vg_text_width(u, VG_BOLD) <= 66 ? VG_BOLD : VG_SMALL;
      vg_text(u, x + 40, f == VG_BOLD ? 294 : 296, f, w ? C_SIGNAL : C_DIM, VG_CENTER);
    } else vg_text(F[i], x + 40, 294, VG_BOLD, on ? C_TEXT : C_DIM, VG_CENTER);
  }
  /* the pads: the lane's steps in signal, the playhead white */
  for (int k = 0; k < 16; k++) {                               /* (SHIFT: the FX, a row a shade) */
    float v = pk >= 0 ? book_val[lane][pk][k] : pat[lane][k]; if (v < 0) v = -v * 0.5f;
    int on = k == lstep[lane];
    if (k > PI_(P_LEN0 + lane)) v = 0;
    uint32_t col = on ? 0xFFFFFF : pk >= 0 ? 0xFFF0E0 : C_SIGNAL;   /* (browsing: the pattern turned to, white) */
    float lvl = on ? 0.6f : v;
    if (shift) { col = fx_on[k] ? C_HOT : C_SIGNAL; lvl = fx_on[k] ? 1.0f : (k / 4) & 1 ? 0.22f : 0.1f; }
    uint32_t key = ((uint32_t)(lvl * 200.0f) << 24) ^ col;
    if (pad_shown[k] != key + 1) { vibe_led_pad(k, col, lvl); pad_shown[k] = key + 1; }
  }
  { static int led_fill = -1; int f = fill_on_pub != 0; if (f != led_fill) { vibe_led_button(VB_RIGHT, 0xFF3D14, f ? 1.0f : 0.0f); led_fill = f; } }
  { static int led_od = -1, led_ou = -1;                           /* OCT- / OCT+ while K1-K6 are drums: repeat, fill */
    int d = k_drums && nr_on, u = k_drums && fill_on_pub;
    if (d != led_od) { vibe_led_button(VB_OCT_DOWN, 0xFF3D14, d ? 1.0f : 0.0f); led_od = d; }
    if (u != led_ou) { vibe_led_button(VB_OCT_UP, 0xFF3D14, u ? 1.0f : 0.0f); led_ou = u; } }
  { static int led_rec = -1, led_nr = -1;
    int r = rec_on ? 1 + blink : 0, nr = nr_on != 0;
    if (r != led_rec) { vibe_led_button(VB_REC, 0xFF3D14, r == 2 ? 1.0f : r ? 0.35f : 0.0f); led_rec = r; }
    if (nr != led_nr) { vibe_led_button(VB_LEFT, 0xFF3D14, nr ? 1.0f : 0.0f); led_nr = nr; } }
  vibe_link_page(PAGE_NAME[page]);
  rings();
  vf_begin();
  if (page == PG_TRACKS) { int x = 70 + tcur * 25 + (tcur / 4) * 4; vf_encoder(VE_A, x - 2, 112, 25, 4); vf_encoder(VE_B, x, 120 + lane * 25, 21, 20); }
  for (int i = 0; i < 4; i++) vf_encoder(VE_1 + i, 12 + i * 115, 236, 111, 26);
  for (int i = 0; i < 6; i++) vf_key(VB_F1 + i, 4 + i * 80, 286, 72, 30);
  vf_end(C_SIGNAL);
}
