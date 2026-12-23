#!/usr/bin/env python3
"""Starts a race in the emulator and drives with the DS buttons. test_drive.py OUT_DIR [drive|pause|pause2|menus|camera|second|timeout|load]
Every run gets its own copy of the master SD card (melonds-ipc/nds-emu), so tests can run side by side.
New game data or sounds: nds-emu master update dethrace --add FILE=CARMA/...
The cache model is on; add about 10 percent to its times for a real DS Lite."""
import json, os, re, subprocess, sys, time
what = sys.argv[2] if len(sys.argv) > 2 else 'drive'; HERE = os.path.dirname(os.path.abspath(__file__))
EMU = os.environ.get('EMU') or os.path.expanduser('~/work/nintendo_ds/melonds-ipc/shims/dethrace')
os.environ.setdefault('NDS_EMU_SET', 'LimitFPS=false;JIT.Enable=false')   # the cache model needs the interpreter
CTL = os.path.expanduser('~/work/nintendo_ds/melonds-ipc/ipc_ctl.py')
out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True); sock = f'/tmp/dethrace{os.getpid()}.sock'

def ipc(*a):
    r = subprocess.run([sys.executable, CTL, '--socket', sock, '--timeout', '60', '--json', *map(str, a)], capture_output=True, text=True)
    return json.loads(r.stdout) if r.stdout.strip() else {'ok': False, 'error': r.stderr}
def run(frames, buttons=None):
    ipc('input', *(['--buttons', buttons] if buttons else ['--clear'])); ipc('step', frames); ipc('input', '--clear')
def shot(name): ipc('screenshot', f'{out}/{name}.png')
def log(): return open(out + '/log.txt', errors='replace').read()
def times(): return re.findall(r'frame_ms=(\d+) draw_ms=(\d+) speed=(-?\d+)', log())

base = next(('0x' + l.split()[0] for l in subprocess.run(['nm', HERE + '/build/dethrace-full.elf'], capture_output=True, text=True).stdout.splitlines() if l.endswith(' gInterface_within_race_mode')), None)
force = next(('0x' + l.split()[0] for l in subprocess.run(['nm', HERE + '/build/dethrace-full.elf'], capture_output=True, text=True).stdout.splitlines() if l.endswith(' NDS_force_race')), None)
f = open(out + '/log.txt', 'w')
emu = subprocess.Popen([EMU, HERE + '/dethrace-full.nds'], env={'MELONDS_CACHE_MODEL': '1', **os.environ, 'SIM_IPC_SOCKET': sock}, stdout=f, stderr=f)
try:
    for _ in range(300):
        time.sleep(.1)
        if os.path.exists(sock) and ipc('ping').get('loaded'): break
    else: sys.exit('the ROM did not load')
    ipc('pause'); n = 0
    # How deep the stack goes: fill the unused part with a pattern, later look how much of it is left.
    low = 0x02FF4000
    def paint():
        sp = int(str(ipc('regs')['r13']), 0) if ipc('regs').get('ok') else 0
        if low < sp - 256 < 0x02FF8000: ipc('write-mem', hex(low), 'a5' * (sp - 256 - low)); return True
        print('stack pointer elsewhere:', hex(sp))
    def stack(when):
        d = bytes.fromhex(ipc('read-mem', hex(low), 0x2000)['hex']); left = next((i for i, b in enumerate(d) if b != 0xa5), len(d))
        print(f'stack, {when}: {left} bytes never used')
    def in_menu(): return base and ipc('read-mem', base, 4).get('hex', '00000000') != '00000000'
    def tap(b, wait=70): run(8, b); run(wait)
    if what == 'menus':       # main menu, its sub-screens, then the screens on the way to a race
        for _ in range(60):
            run(100)
            if 'DRDS|MENU' in log(): break
            run(12, 'a')
        run(200); shot('00_main')
        for k in range(1, 5): tap('down'); shot(f'0{k}_main_down')
        for k in range(4): tap('up')
        for k in range(4):        # the pictures between two menus
            run(8, 'a')
            for m in range(7): run(12); shot(f'1{k}_{m}')
            run(120)
        sys.exit()
    if os.environ.get('RACE') and force: ipc('write-mem', force, int(os.environ['RACE']).to_bytes(4, 'little').hex())
    run(300); painted = paint()
    while 'ENTER MAINLOOP' not in log() and 'DRDS|ERR' not in log() and n < 100:       # A picks the first choice in every menu
        run(100); run(12, 'a'); n += 1
        if emu.poll() is not None: sys.exit('emulator stopped')
    print('presses of A until the race:', n)
    run(700); shot('race_start')
    if painted: stack('loading a race')
    painted = paint()
    if what == 'load': sys.exit()     # RACE=number: only load the race and look at it
    if what == 'timeout':     # RACE= RACE2= as in second, but wait until the time of the first race runs out
        ipc('write-mem', force, int(os.environ['RACE2']).to_bytes(4, 'little').hex())
        run(1500); shot('time_1'); run(900); shot('time_2'); n = 0
        while log().count('ENTER MAINLOOP') < 2 and 'DRDS|ERR' not in log() and n < 70:
            run(100); run(12, 'a'); n += 1
            if n in (2, 4, 6): shot(f'after_{n}')
        run(500); shot('second_race'); run(300, 'a'); shot('second_drive')
    if what == 'second':      # RACE=first RACE2=second track, for a build with EXTRA=-DNDS_DEV_LOG: abort the first race, start the second
        ipc('write-mem', force, int(os.environ['RACE2']).to_bytes(4, 'little').hex())
        run(30, 'start'); run(260); tap('down', 40); tap('down', 40); tap('a', 260); shot('abort'); n = 0
        while log().count('ENTER MAINLOOP') < 2 and 'DRDS|ERR' not in log() and n < 70: run(100); run(12, 'a'); n += 1
        run(500); shot('second_race'); run(300, 'a'); shot('second_drive')
    if what == 'camera':      # for a build with EXTRA=-DNDS_DEV_LOG: straight on, then weaving
        import random
        random.seed(int(os.environ.get('SEED', '0')))
        for _ in range(45): run(random.choice([40, 80, 160]), random.choice(['a', 'a', 'a,left', 'a,right', 'b', 'b,left', 'a,r,left']))
        shot('end')
    if what == 'drive':
        for name, frames, b in [('accelerate', 600, 'a'), ('left', 200, 'a,left'), ('right', 200, 'a,right'), ('brake', 400, 'b'), ('handbrake', 200, 'a,r'), ('camera', 200, 'l,right'), ('map', 40, 'x')]:
            run(frames, b); shot(name)
        run(60); run(40, 'x'); run(60); run(40, 'start'); run(400); shot('pause_menu'); run(20, 'b'); run(400); shot('resumed')
    if what.startswith('pause'):       # every item of the pause menu that comes back to it, driving in between
        parts = {'pause': [(0, 'continue', ''), (3, 'sound', 'a'), (3, 'controls', 'down a')], 'pause2': [(5, 'save', ''), (4, 'load', ''), (7, 'quit', '')]}
        for down, name, more in parts[what]:
            run(200, 'a,left'); run(30, 'start'); run(260)
            for _ in range(down): tap('down', 40)
            shot(name + '_1'); tap('a', 260); shot(name + '_2')
            for m in more.replace('down', 'right').split(): tap(m, 260 if m == 'a' else 60)
            if more: shot(name + '_3')
            for _ in range(4):
                if not in_menu(): break
                tap('b', 200)
            shot(name + '_4')
    if painted: stack('in the race')
finally:
    text = log(); print('last times', times()[-3:]); free = [tuple(map(int, x)) for x in re.findall(r'largest=(\d+) lowest=(\d+)', text)]
    print('largest free piece, last and lowest:', free[-1:]); print([l for l in text.splitlines() if 'DRDS|ERR' in l or 'LOAD_RACE_DONE' in l])
    emu.terminate()
    code = emu.wait(60)       # the launcher checks the card and removes its copy
    print('emulator and card:', 'ok' if code == 0 else f'FAILED ({code}), see the end of log.txt')
