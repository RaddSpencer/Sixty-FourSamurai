"""Online play under attack: two linked copies of the game with a proxy between them that damages packets.

The joiner connects to the proxy, which passes everything on to the host and back, but changes some packets
first (cut short, made longer, random bytes, every field at its extremes, wrong session, unknown types,
floods). It also sends HELLOs from a second address while the host waits. What must happen: neither copy
crashes or hangs; each damaged packet is dropped (the log counts "malformed packets"); a session flooded with
them ends with a message instead of playing on wrongly. Changes that keep a packet well-formed but alter
controls make the two games differ, and the memory comparison must say so (OUT OF STEP).

    python tools/netplay_fuzz.py [--game sams64|sams64_2] [--frames N] [--rate 0.05] [--mode MODE] [--seed S]

MODE: mixed (default: every kind), shape (only malformed packets: the session should play on, or end once
too many arrive), controls (well-formed packets with other controls: OUT OF STEP expected), handshake (only
the pre-session HELLO fuzz, then a clean session).
"""
import argparse, os, random, socket, struct, subprocess, sys, threading, time

ap = argparse.ArgumentParser()
ap.add_argument('--game', default='sams64')
ap.add_argument('--frames', type=int, default=3000)
ap.add_argument('--rate', type=float, default=0.05)
ap.add_argument('--mode', default='mixed')
ap.add_argument('--seed', type=int, default=1)
ap.add_argument('--port', type=int, default=7621)
a = ap.parse_args()

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
exe = os.path.join(root, 'recomp', a.game + '.exe')
cwd = os.path.dirname(exe)
out = os.path.join(root, 'recomp', 'nettest')
os.makedirs(out, exist_ok=True)
rng = random.Random(a.seed)
HOST_PORT, PROXY_PORT = a.port, a.port + 1
INPUT_FIXED = 16 + 4 * 5 + 2 + 2 + 3 * 12

stats = {'passed': 0, 'damaged': 0, 'extra': 0}


def damage(pkt):
    """A damaged copy of pkt (or extra packets), by kind."""
    kinds = ['short', 'long', 'bytes', 'header', 'session', 'type', 'count', 'fields', 'controls', 'garbage']
    if a.mode == 'shape':
        kinds = [k for k in kinds if k != 'controls']
    elif a.mode == 'controls':
        kinds = ['controls']
    k = rng.choice(kinds)
    b = bytearray(pkt)
    if k == 'short':
        return [bytes(b[:rng.randrange(0, len(b))])]
    if k == 'long':
        return [bytes(b + os.urandom(rng.randrange(1, 600)))]
    if k == 'bytes':
        for _ in range(rng.randrange(1, 6)):
            b[rng.randrange(len(b))] = rng.randrange(256)
        return [bytes(b)]
    if k == 'header' and len(b) >= 8:
        b[rng.randrange(8)] ^= 1 << rng.randrange(8)
        return [bytes(b)]
    if k == 'session' and len(b) >= 16:
        b[8:16] = os.urandom(8)
        return [bytes(b)]
    if k == 'type' and len(b) >= 5:
        b[4] = rng.choice([0, 7, 8, 200, 255, 1, 2, 3])
        return [bytes(b)]
    if len(b) >= INPUT_FIXED and b[4] == 5:            # INPUT
        if k == 'count':
            b[INPUT_FIXED - 2 - 36] = rng.choice([65, 128, 255, 0])
            return [bytes(b)]
        if k == 'fields':
            off = 16 + 4 * rng.randrange(5)
            struct.pack_into('<I', b, off, rng.choice([0, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, rng.randrange(1 << 32)]))
            return [bytes(b)]
        if k == 'controls':
            count = b[INPUT_FIXED - 38]
            if count and len(b) >= INPUT_FIXED + 2 * count:
                i = rng.randrange(count)
                v = struct.unpack_from('<H', b, INPUT_FIXED + 2 * i)[0]
                struct.pack_into('<H', b, INPUT_FIXED + 2 * i, v ^ (1 << rng.randrange(10)))
                return [bytes(b)]
    if k == 'garbage':
        return [os.urandom(rng.randrange(0, 700)) for _ in range(rng.randrange(1, 20))]
    return [bytes(b)]


def proxy(stop):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(('127.0.0.1', PROXY_PORT))
    s.settimeout(0.2)
    to_host = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)   # the joiner's side, as the host sees it
    to_host.settimeout(0.0)
    joiner = None
    started = time.time()
    while not stop.is_set():
        try:
            data, addr = s.recvfrom(4096)
            joiner = addr
            outs = [data]
            if a.mode != 'handshake' and rng.random() < a.rate and time.time() - started > 2:
                outs = damage(data); stats['damaged'] += 1
            for o in outs:
                to_host.sendto(o, ('127.0.0.1', HOST_PORT))
            stats['passed'] += 1
        except socket.timeout:
            pass
        except OSError:
            pass
        while True:
            try:
                data, _ = to_host.recvfrom(4096)
            except (BlockingIOError, socket.timeout, OSError):
                break
            if joiner:
                outs = [data]
                if a.mode != 'handshake' and rng.random() < a.rate and time.time() - started > 2:
                    outs = damage(data); stats['damaged'] += 1
                for o in outs:
                    s.sendto(o, joiner)


def stranger(stop):
    """HELLOs and junk from another address while the host waits (and after)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(0.0)
    hello = bytearray(72)
    struct.pack_into('<IBBHQ', hello, 0, 0x32474E48, 1, 2, 0, 0)
    t_end = time.time() + 8
    while not stop.is_set() and time.time() < t_end:
        for pkt in (bytes(hello), os.urandom(rng.randrange(0, 100)), bytes(hello[:rng.randrange(72)])):
            s.sendto(pkt, ('127.0.0.1', HOST_PORT))
            stats['extra'] += 1
        try:
            while True:
                s.recvfrom(4096)
        except (BlockingIOError, OSError):
            pass
        time.sleep(0.01)


base = [exe, '--headless', '--no-sound', '--frames', str(a.frames), '--set', 'fights_60fps=0', '--set', 'versus_reselect=0']
env = {k: v for k, v in os.environ.items() if not (k.startswith('BURIKI_') or k.startswith('SAMS_'))}
script = '1300=coin1;1306=;1400=p1start;1406=;1700=p1b1;1706=;1900=p1b1;1906=;2100=p1b1;2106=;2300=p1b1;2306=;2600=p1right;2780=;2800=p1left;2900='
jscript = '1500=coin1;1506=;1560=p1start;1566=;2000=p1b2;2006=;2500=p1b1;2506='
stop = threading.Event()
threads = [threading.Thread(target=proxy, args=(stop,), daemon=True), threading.Thread(target=stranger, args=(stop,), daemon=True)]
for t in threads:
    t.start()
logs = {n: open(os.path.join(out, 'fuzz_%s.log' % n), 'w') for n in ('host', 'join')}
t0 = time.time()
host = subprocess.Popen(base + ['--input-script', script, '--netplay-host', str(HOST_PORT)], cwd=cwd, stderr=logs['host'], stdout=logs['host'], env=env)
time.sleep(1.0)
join = subprocess.Popen(base + ['--input-script', jscript, '--netplay-join', '127.0.0.1:%d' % PROXY_PORT], cwd=cwd, stderr=logs['join'], stdout=logs['join'], env=env)
codes = {}
for name, p in (('host', host), ('join', join)):
    try:
        codes[name] = p.wait(timeout=max(5, a.frames / 40.0 + 90 - (time.time() - t0)))
    except subprocess.TimeoutExpired:
        p.kill(); codes[name] = 'hung (killed)'
stop.set()
for f in logs.values():
    f.close()

crashed = False
for name in ('host', 'join'):
    text = open(os.path.join(out, 'fuzz_%s.log' % name), errors='replace').read()
    lines = [l for l in text.splitlines() if l.startswith('[netplay]') or l.startswith('[stop]') or 'fatal' in l.lower() or 'crash' in l.lower() or 'exception' in l.lower()]
    print('%s: exit %s' % (name, codes[name]))
    for l in lines[-14:]:
        print('   ' + l)
    if codes[name] == 'hung (killed)' or 'exception' in text.lower() or 'access violation' in text.lower():
        crashed = True
print('proxy: %d passed, %d damaged, %d stranger packets' % (stats['passed'], stats['damaged'], stats['extra']))
print('RESULT: %s' % ('FAIL (crash or hang)' if crashed else 'no crash or hang'))
sys.exit(1 if crashed else 0)
