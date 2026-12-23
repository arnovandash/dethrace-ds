#!/usr/bin/env python3
"""Converts the game's own sounds for the DS. make_sounds.py CARMA_DIR [CARMA_DIR ...]
Reads DATA/SOUND/SOUND.TXT, its WAV files and MUSIC/Track*.ogg of the first folder. Writes DATA/SOUND/DSSOUND.BIN (all samples, IMA ADPCM)
and MUSIC/DSnn.IMA (22 kHz mono IMA ADPCM) into every folder given. Needs cc and, for the music, ffmpeg.
The results hold copyrighted game data: never commit them."""
import glob, os, re, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); MUSIC_RATE = 22050
if len(sys.argv) < 2: sys.exit(__doc__)
src, enc = sys.argv[1], HERE + '/build/ima_encode'
os.makedirs(HERE + '/build', exist_ok=True)
subprocess.run(['cc', '-O2', '-o', enc, HERE + '/ima_encode.c'], check=True)

def sample(path):
    d = open(path, 'rb').read(); i, rate, data = 12, 0, b''
    while i + 8 <= len(d):
        tag, n = d[i:i + 4], struct.unpack('<I', d[i + 4:i + 8])[0]
        if tag == b'fmt ':
            fmt, ch, rate, _, _, bits = struct.unpack('<HHIIHH', d[i + 8:i + 24])
            assert (fmt, ch, bits) == (1, 1, 8), path
        if tag == b'data': data = d[i + 8:i + 8 + n]; break
        i += 8 + n + (n & 1)
    pcm = struct.pack('<%dh' % len(data), *((b - 128) * 256 for b in data))
    ima = subprocess.run([enc, 'sample'], input=pcm, capture_output=True, check=True).stdout
    return os.path.basename(path).upper(), rate, ima

def music(path):
    n = int(re.search(r'(\d+)\.ogg$', path).group(1))
    pcm = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-ac', '1', '-ar', str(MUSIC_RATE), '-f', 's16le', '-'], capture_output=True, check=True).stdout
    return n, subprocess.run([enc, 'stream'], input=pcm, capture_output=True, check=True).stdout

def write(name, data):
    for dst in sys.argv[1:]:
        os.makedirs(os.path.dirname(f'{dst}/{name}'), exist_ok=True)
        open(f'{dst}/{name}', 'wb').write(data)
    print(f'{name}: {len(data) // 1024} KB')

with ThreadPoolExecutor(6) as pool:
    # Header: "DSS1", count; per sample name[16], offset, bytes, rate, samples. Samples start on a 512-byte sector.
    # Only the samples the game's list names: every entry costs memory.
    names = set(re.findall(r'[A-Z0-9!_]+\.WAV', open(src + '/DATA/SOUND/SOUND.TXT', encoding='latin-1').read().upper()))
    all_ = sorted(pool.map(sample, [f for f in glob.glob(src + '/DATA/SOUND/*') if os.path.basename(f).upper() in names]))
    if len(all_) != len(names): print('missing:', names - {a[0] for a in all_})
    pos = (8 + 32 * len(all_) + 511) & ~511; head, body = b'DSS1' + struct.pack('<I', len(all_)), b''
    for name, rate, ima in all_:
        head += struct.pack('<16sIIII', name.encode(), pos + len(body), len(ima), rate, max(0, len(ima) - 4) * 2)
        body += ima + bytes(-len(ima) % 512)
    write('DATA/SOUND/DSSOUND.BIN', head + bytes(pos - len(head)) + body)
    for n, ima in pool.map(music, sorted(glob.glob(src + '/MUSIC/Track*.ogg'))): write(f'MUSIC/DS{n:02d}.IMA', ima)
