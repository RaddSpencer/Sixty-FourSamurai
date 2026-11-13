"""Post-process N64Recomp's C output for the runtime.

1. Make it valid C++ (the runtime compiles it as C++ so memory access can go through proxy
   objects, see recomp/runtime/hw_mem.h). Jump-table code declares "gpr jr_addend_X = v;"
   mid-function, and C++ forbids a goto jumping past an initialised declaration. Splitting
   it into a declaration plus an assignment is allowed and behaves the same.

2. Indirect jumps N64Recomp doesn't recognise as jump tables (listed in an optional file, see
   below). It turns `jr $reg` into a call to whatever function starts at the address, which fails
   when the address is inside the same function. Each listed jump becomes a switch on the address
   with a goto to each known target, and labels are added at the targets.

3. Add a safe point after every branch label (HW_LABEL_TICK, see runtime/trace.h). Every loop
   goes through a label, so virtual time keeps moving and interrupts get delivered even in
   loops that call no functions (e.g. waiting for vblank). Labels sit on instruction
   boundaries (N64Recomp copies delay-slot instructions into each branch), so taking an
   interrupt there is safe.

Usage: fix_generated.py <generated dir> [indirect jumps file]
  Indirect jumps file: one jump per line, "<jr address> <table address> <target> <target> ...",
  hex, '#' starts a comment. Addresses only, from reading the game's code (NOTES.md).
"""
import glob, os, re, sys
decl = re.compile(r'^(\s*)gpr (jr_addend_\w+) = (.*);\s*$', re.M)
label = re.compile(r'^(L_[0-9A-F]{8}):\s*$', re.M)
func_start = re.compile(r'^RECOMP_FUNC void (func_[0-9A-F]{8})\(', re.M)

jumps = []
if len(sys.argv) > 2 and os.path.exists(sys.argv[2]):
    for line in open(sys.argv[2]):
        f = line.split('#')[0].split()
        if f:
            jumps.append((int(f[0], 16), int(f[1], 16), [int(x, 16) for x in f[2:]]))

def fix_jump(src, jr, table, targets):
    """Rewrite the indirect jump at `jr` in src (if it is in this file). Returns (src, done)."""
    m = re.search(r'^\s*// 0x%08X: jr\s+\$\w+\s*$' % jr, src, re.M)
    if not m:
        return src, False
    starts = [s.start() for s in func_start.finditer(src)]
    fstart = max(s for s in starts if s < m.start())
    fend = src.find('\n;}', m.start())
    body = src[fstart:fend]
    off = m.start() - fstart
    call = re.compile(r'\n(\s*)LOOKUP_FUNC\((ctx->r\d+)\)\(rdram, ctx\);\n\s*TRACE_RETURN\(\)\n\s*return;')
    c = call.search(body, off)
    if not c or c.start() - off > 400:
        sys.exit('fix_generated: the jump at %08X is not the indirect tail call expected' % jr)
    ind, reg = c.group(1), c.group(2)
    cases = ''.join('%s    case 0x%08X: goto L_%08X;\n' % (ind, t, t) for t in sorted(set(targets)))
    switch = ('\n%sswitch ((uint32_t)%s) {\n%s%s    default: switch_error(__func__, 0x%08X, 0x%08X);\n%s}'
              % (ind, reg, cases, ind, jr, table, ind))
    body = body[:c.start()] + switch + body[c.end():]
    for t in sorted(set(targets)):
        if re.search(r'^L_%08X:' % t, body, re.M):
            continue
        # The instruction's own place is its last copy in the function (a delay-slot copy comes earlier).
        spots = [s.start() for s in re.finditer(r'^\s*// 0x%08X: ' % t, body, re.M)]
        if not spots:
            sys.exit('fix_generated: jump target %08X is not in the function holding %08X' % (t, jr))
        body = body[:spots[-1]] + 'L_%08X:\n' % t + body[spots[-1]:]
    return src[:fstart] + body + src[fend:], True

n_decl = n_label = 0
done = set()
for path in glob.glob(os.path.join(sys.argv[1], 'funcs_*.c')):
    src = open(path).read()
    if 'HW_LABEL_TICK' in src:
        continue  # already processed
    src, a = decl.subn(r'\1gpr \2; \2 = \3;', src)
    for jr, table, targets in jumps:
        src, ok = fix_jump(src, jr, table, targets)
        if ok:
            done.add(jr)
    src, b = label.subn(r'\1:\n    HW_LABEL_TICK()', src)
    n_decl += a
    n_label += b
    open(path, 'w').write(src)
missing = [j for j, _, _ in jumps if j not in done]
if missing:
    sys.exit('fix_generated: indirect jumps not found: ' + ', '.join('%08X' % j for j in missing))
print('split %d jump-table declarations, rewrote %d indirect jumps, added %d loop safe points'
      % (n_decl, len(done), n_label))
