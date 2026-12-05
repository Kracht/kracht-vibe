#!/usr/bin/env python3
"""The demo takes, played on the firmware (see HOW-TO-PLAY.md): every move below is a key press, a pad tap or an
encoder turn at its place in the bar, rendered with the SDK's wasmtest on build/kracht.wasm. Before PLAY the values
are set as parameters (silent, as a hand would have set them before starting); from PLAY on everything is played.

    python3 demos/live/takes.py            all six  ->  demos/live/<take>.wav/.mp3 and site/assets/demos/<f>.mp3
    python3 demos/live/takes.py deep       one of them

The synth parts on IN 1 (pad, stabs, acid) are not KRACHT: they are drawn here, simple and seeded, and stand for
whatever you plug in. Work files: build/demos/.
"""
import json, os, subprocess, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
SDK = os.path.abspath(os.environ.get('SDK', os.path.join(ROOT, '..', 'vibe-fm-sdk')))
WASM = os.path.join(ROOT, 'build', 'kracht.wasm')
WORK = os.path.join(ROOT, 'build', 'demos')
SR = 48000

# ---- the firmware's ids (kracht.c / kick.h, SDK) ----------------------------------------------------------------
BTN = dict(F1=0, F2=1, F3=2, F4=3, F5=4, F6=5, SHIFT=6, MINUS=7, PLUS=8, K1=10, K2=11, K3=12, K4=13, K5=14, K6=15, PLAY=23, STOP=22)
LANE_KEY = ['F1', 'F2', 'F3', 'F4']                       # kick, hat, open, clap
PAR = dict(tune=0, decay=10, click=14, drive=22,          # the kick's (kick.h order)
           rumble=30, r_tone=31, r_drive=32, duck=33, release=34, h_decay=35, h_tone=36, o_decay=37, c_decay=38,
           in_gain=39, sc_depth=40, glue=41, tempo=43, swing=44, lv_hat=46)
BOOK = [['four', 'four, pickup', 'rolling', 'gallop', 'double end', 'broken', 'half', 'out'],
        ['offbeat', 'sixteenths', 'eighths', 'offbeat + ghost', 'gallop', 'rolling', 'drive', 'out'],
        ['offbeat', 'offbeat accent', 'every other', 'bar end', 'offbeat + 16th', 'ghost run', 'out'],
        ['two & four', 'two & four, ghost', 'push', 'double end', 'industrial', 'four only', 'every beat', 'out']]
ENC = {1: 0, 2: 1, 3: 2, 4: 3}


def rumble_06(v):
    """A rumble value of 0.3-0.6.0 -> the 0.6.1 value with the same gain (0.6.1: 3.4 · v^1.5, before: 1.6 · v²)."""
    return round((1.6 * v * v / 3.4) ** (2 / 3), 3)


class Take:
    """One take: steps for wasmtest. t is seconds; bar(n, beat) is the time of bar n (1 = the first after PLAY)."""
    def __init__(self, bpm):
        self.bpm, self.steps, self.t = bpm, [], 0.2
        self.beat = 60.0 / bpm; self.barlen = 4 * self.beat; self.t0 = None
        self.at = [0, 0, 0, 0]                                 # each lane's book entry (fresh start: 0)
        self.deadline = None                                   # a move must be pressed before the bar it lands on

    # -- the hand
    def ev(self, t, *e): self.steps.append({'t': round(t, 4), 'ev': list(e)})
    def press(self, name, t=None, gap=0.12):
        t = self.t if t is None else t
        self.ev(t, 3, BTN[name], 1, 0); self.ev(t + 0.06, 3, BTN[name], 0, 0)
        self.t = t + gap; return self.t
    def param(self, name, v): self.steps.append({'t': round(self.t, 4), 'param': [PAR[name], float(v)]}); self.t += 0.01
    def pattern(self, lane, name, t=None, back=False):
        """the lane's key, then F5 (back: SHIFT + F5) as often as the book needs to reach `name`"""
        n = len(BOOK[lane]); to = BOOK[lane].index(name)
        k = ((self.at[lane] - to) if back else (to - self.at[lane])) % n
        self.press(LANE_KEY[lane], t)
        if back: self.ev(self.t, 3, BTN['SHIFT'], 1, 0); self.t += 0.06
        for _ in range(k): self.press('F5')
        if back: self.ev(self.t, 3, BTN['SHIFT'], 0, 0); self.t += 0.06
        self.at[lane] = to; self.check()
    def check(self):
        if self.deadline is not None and self.t > self.deadline:
            raise SystemExit(f'a move runs into the bar it should land on ({self.t - self.deadline:.2f} s late)')
    def out(self, lane):                                       # F5 held 1 s and let go: the lane's "out" (stopped: at once)
        self.press(LANE_KEY[lane]); self.ev(self.t, 3, BTN['F5'], 1, 0); self.ev(self.t + 1.15, 3, BTN['F5'], 0, 0)
        self.t += 1.3; self.at[lane] = len(BOOK[lane]) - 1
    def mute(self, lanes, t=None):                             # SHIFT + F1-F4: a toggle, on the next bar while it plays
        t = self.t if t is None else t
        self.ev(t, 3, BTN['SHIFT'], 1, 0); self.t = t + 0.06
        for l in lanes: self.press(LANE_KEY[l])
        self.ev(self.t, 3, BTN['SHIFT'], 0, 0); self.t += 0.06; self.check()
    def taps(self, pad, n, t=None, vel=0.9):                   # a pad n times, 110 ms apart (off -> hit -> accent -> ghost)
        t = self.t if t is None else t
        for i in range(n): self.ev(t + i * 0.11, 1, pad - 1, 1, vel); self.ev(t + i * 0.11 + 0.05, 1, pad - 1, 0, 0)
        self.t = t + n * 0.11
    def turn(self, enc, units, t, beats):                      # an encoder, one small turn every 1/20 s
        dur = beats * self.beat; n = max(1, round(dur * 20))
        for i in range(n): self.ev(t + i * dur / n, 4, ENC[enc], 0, round(units / n, 4))
    def play(self, settle=3.2):                                # PLAY, after the setup's sounds and the bakes have settled
        self.param('tempo', self.bpm)                          # (the take's tempo: set with the rest, before PLAY)
        self.t += settle; self.t0 = self.t; self.press('PLAY')
    def bar(self, n, beat=1.0): return self.t0 + (n - 1) * self.barlen + (beat - 1) * self.beat
    def before(self, n, beat=1.5):                             # "pressed during the bar before"
        self.deadline = self.bar(n); return self.bar(n - 1, beat)


# ---- the synth parts on IN 1 ------------------------------------------------------------------------------------
def mtof(m): return 440.0 * 2 ** ((m - 69) / 12)
def saw(f, t, ph=0.0):
    x = (f * t + ph) % 1.0; return 2 * x - 1
def onepole_lp(x, fc):
    a = np.exp(-2 * np.pi * fc / SR); y = np.empty_like(x); s = 0.0
    for i in range(len(x)): s = (1 - a) * x[i] + a * s; y[i] = s
    return y
def svf_lp(x, fc, q):                                          # a resonant low-pass whose cutoff may move (fc: array)
    y = np.empty_like(x); lo = bp = 0.0; fc = np.broadcast_to(fc, x.shape)
    for i in range(len(x)):
        f = 2 * np.sin(np.pi * min(fc[i], SR / 6) / SR); hi = x[i] - lo - q * bp; bp += f * hi; lo += f * bp; y[i] = lo
    return y

def synth(kind, bpm, start, seconds):
    n = int(seconds * SR); out = np.zeros(n); t = np.arange(n) / SR; beat = 60 / bpm; bar = 4 * beat
    rng = np.random.default_rng(7)
    if kind == 'pad':                                          # F minor, two bars a chord, slow swell
        chords = [[53, 56, 60, 65], [49, 53, 56, 61], [56, 60, 63, 68], [51, 55, 58, 63]]
        for c, ch in enumerate(chords * 3):
            a, b = start + c * 2 * bar, start + (c + 1) * 2 * bar + 0.3
            i0, i1 = int(max(a, 0) * SR), min(n, int(b * SR))
            if i0 >= n: break
            tt = t[i0:i1] - a; env = np.minimum(1, tt / 0.8) * np.minimum(1, (b - a - tt) / 0.6)
            for m in ch:
                for d in (-0.08, 0.08): out[i0:i1] += saw(mtof(m) * 2 ** (d / 12), tt, rng.random()) * env * 0.05
        out = onepole_lp(onepole_lp(out, 1400), 1400)
    elif kind == 'stab':                                       # Fm7 on every offbeat, short
        ch = [53, 56, 60, 63]; k = 0
        while True:
            a = start + k * beat + beat / 2; k += 1
            if a > seconds: break
            i0, i1 = int(a * SR), min(n, int((a + 0.25) * SR)); tt = t[i0:i1] - a
            env = np.exp(-tt / 0.07)
            for m in ch: out[i0:i1] += saw(mtof(m), tt) * env * 0.09
        out = svf_lp(out, 2500.0, 0.9)
    elif kind == 'acid':                                       # sixteenths in F, accents, the filter opening on each note
        notes = [41, 41, 53, 41, 44, 41, 48, 41, 41, 53, 41, 46, 41, 44, 48, 51]
        acc = [1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0]; s16 = beat / 4
        x = np.zeros(n); fc = np.full(n, 300.0); k = 0
        while True:
            a = start + k * s16
            if a > seconds: break
            m = notes[k % 16]; ac = acc[k % 16]; k += 1
            i0, i1 = int(a * SR), min(n, int((a + s16 * 0.9) * SR)); tt = t[i0:i1] - a
            x[i0:i1] = saw(mtof(m), tt) * (0.22 if ac else 0.15)
            fc[i0:i1] = 250 + (2600 if ac else 1300) * np.exp(-tt / 0.09)
        out = np.tanh(svf_lp(x, fc, 0.25) * 2.5) * 0.35
    out[: int(max(start, 0) * SR)] = 0
    return out.astype(np.float32)


# ---- the six takes ----------------------------------------------------------------------------------------------
def deep():
    k = Take(136)
    for _ in range(4): k.press('F6')                           # RUMBLE
    for p, v in [('rumble', rumble_06(0.92)), ('r_tone', 0.12), ('duck', 0.92), ('release', 0.7), ('in_gain', 0.6),
                 ('sc_depth', 0.92), ('h_decay', 60), ('h_tone', 0.30), ('c_decay', 420)]: k.param(p, v)
    k.out(1); k.out(2); k.out(3); k.press('K5')
    k.play()
    k.pattern(1, 'offbeat + ghost', k.before(2))
    k.pattern(2, 'every other', k.before(3)); k.turn(2, (0.55 - 0.12) * 60, k.bar(3), 12)       # R tone 12 -> 55, three bars
    k.pattern(3, 'four only', k.before(4), back=True)
    k.pattern(1, 'rolling', k.before(5))
    k.pattern(2, 'offbeat', k.before(6), back=True)
    k.press('K3', k.bar(6)); k.turn(2, (0.60 - 0.30) * 60, k.bar(6, 1.5), 3)                   # hat tone 30 -> 60
    return k, 6.25, 'pad'

def swung():
    k = Take(138)
    k.press('F6')                                              # KRACHT
    for p, v in [('swing', 0.28), ('decay', 200), ('tune', 52), ('click', 0.5), ('glue', 0.4), ('rumble', rumble_06(0.35))]: k.param(p, v)
    k.pattern(1, 'rolling'); k.pattern(2, 'offbeat + 16th')
    k.press('F4')
    for pad in (3, 8, 11, 15): k.taps(pad, 3); k.t += 0.12     # the clap's ghosts around the backbeat: ..o.X..o..o.X.o.
    k.mute([2, 3]); k.press('K3')
    k.play()
    k.mute([2], k.before(2))
    k.mute([3], k.before(3)); k.pattern(1, 'gallop', back=True)
    k.press('F1', k.bar(4, 1.25)); k.taps(8, 3)               # a kick ghost before the third beat, heard as you tap
    k.turn(2, 0.4 * 60, k.bar(4, 1.5), 8)                      # hat tone up over two bars
    k.pattern(1, 'drive', k.before(5, 2.5)); k.mute([3])
    k.pattern(1, 'rolling', k.before(6), back=True); k.mute([3])
    return k, 6.25, None

def driving():
    k = Take(145)
    k.press('F6')
    for p, v in [('tune', 48), ('decay', 320), ('drive', 14), ('rumble', rumble_06(0.60)), ('in_gain', 0.55),
                 ('sc_depth', 0.85), ('release', 0.45), ('h_tone', 0.20)]: k.param(p, v)
    k.pattern(1, 'sixteenths'); k.pattern(2, 'offbeat accent'); k.mute([2, 3]); k.press('K3')
    k.play()
    k.turn(2, (0.95 - 0.20) * 60, k.bar(1, 1.25), 23)          # one hand opens the hat tone over the whole take
    k.mute([2], k.before(2))
    k.mute([3], k.before(3))
    k.pattern(0, 'double end', k.before(4))
    k.pattern(1, 'drive', k.before(5)); k.pattern(2, 'ghost run')
    k.pattern(0, 'four', k.before(6)); k.pattern(3, 'double end')
    return k, 6.25, 'stab'

def rolling():
    k = Take(148)
    k.press('F6'); k.press('F6')                               # PSY
    for p, v in [('rumble', rumble_06(0.85)), ('release', 0.25), ('duck', 0.95), ('in_gain', 0.5), ('sc_depth', 0.95),
                 ('lv_hat', 0.5)]: k.param(p, v)
    k.pattern(2, 'ghost run'); k.mute([2, 3])
    k.play()
    k.mute([2], k.before(2))
    k.mute([3], k.before(3))
    k.pattern(1, 'rolling', k.before(4))
    k.press('F1', k.bar(5, 3.0)); k.taps(16, 3)                # a kick ghost before the one
    k.pattern(3, 'double end', k.before(6))
    return k, 6.25, 'acid'

def brk():
    k = Take(150)
    k.param('rumble', rumble_06(0.60)); k.pattern(1, 'sixteenths'); k.press('K5')
    k.play()
    k.pattern(0, 'four, pickup', k.before(2))
    k.pattern(0, 'half', k.before(3)); k.mute([2])
    k.turn(1, (rumble_06(0.95) - rumble_06(0.60)) * 60, k.bar(3), 8)                          # rumble up over two bars
    k.mute([0, 1, 3], k.before(4, 1.5)); k.pattern(0, 'four')                                  # lands silently
    t, gap = k.bar(4), 0.25 * k.beat                           # a clap roll on the D key, three beats, faster and faster
    while t < k.bar(4, 4.0) - 0.3:
        k.ev(t, 2, 2, 1, 0.8); k.ev(t + 0.04, 2, 2, 0, 0); t += gap; gap = max(0.0625 * k.beat, gap * 0.86)
    k.mute([0, 1, 2, 3], k.before(5, 3.3))                     # (after the roll: SHIFT + a key would tune the kick)
    k.turn(1, (rumble_06(0.65) - rumble_06(0.95)) * 60, k.bar(5), 1)                          # rumble back down
    k.pattern(0, 'rolling', k.before(6))
    k.pattern(0, 'double end', k.before(7)); k.pattern(3, 'double end')
    return k, 7.25, None

def fx():
    k = Take(150)
    k.press('F6'); k.param('rumble', rumble_06(0.60))         # KRACHT, the default pattern
    k.play()
    def throw(pad, bar, beat, beats, vel=0.8, end=None):
        t = k.bar(bar, beat); k.ev(t, 3, BTN['SHIFT'], 1, 0); k.ev(t + 0.03, 1, pad - 1, 1, vel)
        e = end if end is not None else t + beats * k.beat
        k.ev(e, 1, pad - 1, 0, 0); k.ev(e + 0.01, 3, BTN['SHIFT'], 0, 0)
    throw(13, 4, 4, 1)                                         # DELAY, rings on into bar 5
    throw(8, 6, 4, 1)                                          # REVERSE
    throw(3, 8, 3, 2)                                          # REPEAT 1/4
    throw(5, 10, 1, 0, vel=0.2, end=k.bar(11, 2))              # TAPE STOP, soft, held: the take ends on the halt
    return k, 9.6, None

TAKES = {  # site name: (builder, file name in demos/live)
    'deep': (deep, '03-berghain-rumble'), 'swung': (swung, '04-liebing-groove'), 'driving': (driving, '05-faki-drive'),
    'rolling': (rolling, '08-psy-acid'), 'break': (brk, '10-break-drop'), 'fx': (fx, '11-fx-throws')}


# ---- render -----------------------------------------------------------------------------------------------------
def wasmtest():
    """the SDK's wasmtest with one addition: a step {"param": [id, value]} sets a parameter (as a DAW would)"""
    src = open(os.path.join(SDK, 'tools', 'wasmtest.mjs')).read()
    hook = '    if (s.shot) shots.push(s.shot);'
    if hook not in src: raise SystemExit('wasmtest changed: the line to hook into is gone')
    src = src.replace(hook, '    if (s.param) e.vibe_wasm_param_set(s.param[0], s.param[1]);\n' + hook)
    p = os.path.join(SDK, 'tools', '.wasmtest-param.mjs'); open(p, 'w').write(src); return p

def write_wav(path, x):
    import wave
    x = np.clip(x, -1, 1); d = (x * 32767).astype('<i2').tobytes()
    with wave.open(path, 'wb') as w: w.setnchannels(1 if x.ndim == 1 else 2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(d)

def render(name, wt):
    build, file = TAKES[name]
    k, bars, inp = build()
    seconds = k.t0 + bars * k.barlen + 1.5
    d = os.path.join(WORK, name); os.makedirs(d, exist_ok=True)
    if os.environ.get('SHOTS'):                                # SHOTS=1: the display at the end of every bar, to check the moves
        k.steps += [{'t': round(k.bar(b, 4.8), 4), 'shot': f'bar{b:02d}'} for b in range(1, int(bars) + 2)]
    script = {'seconds': round(seconds, 3), 'steps': sorted(k.steps, key=lambda s: s['t'])}
    if inp:
        write_wav(os.path.join(d, 'in1.wav'), synth(inp, k.bpm, k.t0, seconds)); script['input'] = 'in1.wav'
    json.dump(script, open(os.path.join(d, 'take.json'), 'w'))
    r = subprocess.run(['node', wt, WASM, os.path.join(d, 'take.json'), d], capture_output=True, text=True)
    if r.returncode: raise SystemExit(r.stderr)
    stats = json.loads(r.stdout.strip().splitlines()[-1])
    length = bars * k.barlen
    wav = os.path.join(HERE, file + '.wav'); mp3 = os.path.join(HERE, file + '.mp3')
    site = os.path.join(ROOT, 'site', 'assets', 'demos', name + '.mp3')
    af = f'atrim={k.t0:.4f}:{k.t0 + length:.4f},asetpts=PTS-STARTPTS,afade=t=out:st={length - 0.25:.3f}:d=0.25'
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', os.path.join(d, 'audio.wav'), '-af', af, '-c:a', 'pcm_s16le', wav], check=True)
    for out in (mp3, site):
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', wav, '-c:a', 'libmp3lame', '-b:a', '192k', out], check=True)
    print(f'{name:8s} {file:20s} {length:5.2f} s  peak {stats["peak"]:.3f}  PLAY at {k.t0:.2f} s')

if __name__ == '__main__':
    names = sys.argv[1:] or list(TAKES)
    wt = wasmtest()
    try:
        for n in names: render(n, wt)
    finally: os.unlink(wt)
