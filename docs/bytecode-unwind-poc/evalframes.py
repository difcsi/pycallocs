#!/usr/bin/env python3
"""Make the interpreter loop itself a transition into the interpreted frames.

    evalframes.py INTERPRETER_IN INTERPRETER_OUT

for the patched CPython (python) or the patched Lua (lua); which one is told
from the symbols in the binary.

With the native-call entry points (_Py_CallNativeFromPython, lua_callnative)
a debugger sees Python or Lua callers only below native code that was reached
through them.  This tool lifts the restriction for a debugger that can read
fs_base in frame rules (the patched gdb, contrib/gdb): it writes a copy of
the interpreter in which the frame information of the interpreter loop
(_PyEval_EvalFrameDefault, luaV_execute), as debuggers see it, says that the
loop's caller is the *current interpreted frame*.  Then any native frame the
interpreter is running -- a builtin, an extension or library function, a
ctypes call, the loop itself -- has the Python or Lua frames below it.

How.  The compiler's frame information for the loop is in .eh_frame; a
debugger prefers an entry in .debug_frame with the same start address.  The
entry added here is the compiler's own, instruction for instruction (so the
loop's CFA and locals stay right), with two rules put in front:

  RA   the current interpreted frame's PC, if there is one;
       else *(CFA-8), the loop's real return address
  r12  that frame (the register that carries the frame for the rules of the
       interpreter's PC space); else what the loop saved

"The current frame" is found through a thread-local of the interpreter, which
is found through fs_base:

  CPython  _Py_tss_tstate, or _Py_tss_gilstate while the thread has released
           the GIL; then tstate->current_frame, stepping over entry frames
  Lua      luaW_running, the thread whose loop is the innermost one running;
           then L->ci, stepping over the CallInfos of C functions and from a
           thread's base to the thread below it (a coroutine's resumer)

A thread with no such state, or no interpreted frame, falls back to the real
return address, i.e. unwinds natively as before.  The compiler's own rules
for r12 are left out of the copy, or they would override ours after the
prologue.

Why a copy and not the build's own binary: stock gdb cannot read fs_base in a
frame rule and stops with an error at the first frame of the loop.  It keeps
working on INTERPRETER_IN.

Everything the rules need is read from the binary: structure offsets from the
PYUNW_* or LUAW_* absolute symbols, the thread-local's offset from the TLS
segment.  Works when the interpreter is the main program, not a shared
library, so that its TLS block is at a fixed offset from fs_base.  Needs nm,
readelf, objcopy.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gencfi import assemble, sleb, uleb     # noqa: E402

DW_CFA_val_expression = 0x16
R12, FS_BASE = 12, 58


def run(*cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


def symbols(path):
    """name -> (value, size or None)"""
    out = {}
    for line in run('nm', '-S', path).splitlines():
        parts = line.split()
        if len(parts) == 4:
            out[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
        elif len(parts) == 3:
            out[parts[2]] = (int(parts[0], 16), None)
    return out


def section(path, name):
    """(vaddr, file offset, size) of a section"""
    for line in run('readelf', '-SW', path).splitlines():
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)', line)
        if m and m.group(1) == name:
            return tuple(int(m.group(i), 16) for i in (2, 3, 4))
    raise SystemExit('%s: no %s section' % (path, name))


def tls_block(path):
    """(memsz, align) of the TLS segment"""
    for line in run('readelf', '-lW', path).splitlines():
        f = line.split()
        if f and f[0] == 'TLS':
            return int(f[5], 16), int(f[-1], 16)
    raise SystemExit('%s: no TLS segment' % path)


def read_uleb(b, i):
    v = shift = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7f) << shift
        shift += 7
        if not c & 0x80:
            return v, i


def read_sleb(b, i):
    v = shift = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7f) << shift
        shift += 7
        if not c & 0x80:
            if c & 0x40:
                v -= 1 << shift
            return v, i


def read_encoded(b, i, enc, vaddr):
    """A DW_EH_PE-encoded pointer at b[i], which lives at address vaddr."""
    fmt = {0x00: '<Q', 0x03: '<I', 0x04: '<Q', 0x0b: '<i', 0x0c: '<q'}.get(enc & 0x0f)
    if fmt is None:
        raise SystemExit('unsupported pointer encoding %#x' % enc)
    (v,) = struct.unpack_from(fmt, b, i)
    if enc & 0x70 == 0x10:              # pcrel
        v += vaddr
    elif enc & 0x70:
        raise SystemExit('unsupported pointer encoding %#x' % enc)
    return v, i + struct.calcsize(fmt)


def parse_cie(b, start, end):
    p = start + 4                       # past the CIE id
    version = b[p]
    p += 1
    z = b.index(0, p)
    aug = b[p:z].decode()
    p = z + 1
    code_align, p = read_uleb(b, p)
    data_align, p = read_sleb(b, p)
    if version == 1:
        ra = b[p]
        p += 1
    else:
        ra, p = read_uleb(b, p)
    enc = 0x00
    if aug.startswith('z'):
        auglen, p = read_uleb(b, p)
        q = p
        for letter in aug[1:]:
            if letter == 'R':
                enc = b[q]
                q += 1
            elif letter == 'L':
                q += 1
            elif letter == 'P':
                _, q = read_encoded(b, q + 1, b[q] & 0x7f, 0)
        p += auglen
    elif aug:
        raise SystemExit('unsupported CIE augmentation %r' % aug)
    return dict(aug=aug, code_align=code_align, data_align=data_align, ra=ra,
                enc=enc, initial=bytes(b[p:end]))


def find_fde(eh, vaddr, target):
    """The (CIE, FDE instructions) of the .eh_frame entry starting at target."""
    pos, cies = 0, {}
    while pos + 4 <= len(eh):
        (length,) = struct.unpack_from('<I', eh, pos)
        if length == 0:
            break
        start, end = pos + 4, pos + 4 + length
        (cid,) = struct.unpack_from('<I', eh, start)
        if cid == 0:
            cies[pos] = parse_cie(eh, start, end)
        else:
            cie = cies[start - cid]
            begin, p = read_encoded(eh, start + 4, cie['enc'], vaddr + start + 4)
            _, p = read_encoded(eh, p, cie['enc'] & 0x0f, 0)
            if cie['aug'].startswith('z'):
                auglen, p = read_uleb(eh, p)
                p += auglen
            if begin == target:
                return cie, bytes(eh[p:end])
        pos = end
    return None


def instructions(b):
    """Split a CFA program: yields (bytes, register it sets a rule for or None,
    factored save offset or None)."""
    i = 0
    while i < len(b):
        s, op = i, b[i]
        i += 1
        reg = off = None
        hi, lo = op & 0xc0, op & 0x3f
        if hi == 0x40:                              # advance_loc
            pass
        elif hi == 0x80:                            # offset
            reg = lo
            off, i = read_uleb(b, i)
        elif hi == 0xc0:                            # restore
            reg = lo
        elif op in (0x00, 0x0a, 0x0b):              # nop, remember/restore_state
            pass
        elif op in (0x02, 0x03, 0x04):              # advance_loc1/2/4
            i += {0x02: 1, 0x03: 2, 0x04: 4}[op]
        elif op in (0x05, 0x2f):                    # offset_extended, GNU negative
            reg, i = read_uleb(b, i)
            off, i = read_uleb(b, i)
            if op == 0x2f:
                off = -off
        elif op in (0x06, 0x07, 0x08):              # restore_extended, undefined, same_value
            reg, i = read_uleb(b, i)
        elif op in (0x09, 0x14):                    # register, val_offset
            reg, i = read_uleb(b, i)
            _, i = read_uleb(b, i)
        elif op == 0x0c:                            # def_cfa
            _, i = read_uleb(b, i)
            _, i = read_uleb(b, i)
        elif op in (0x0d, 0x0e, 0x2e):              # def_cfa_register/offset, GNU_args_size
            _, i = read_uleb(b, i)
        elif op == 0x0f:                            # def_cfa_expression
            n, i = read_uleb(b, i)
            i += n
        elif op in (0x10, 0x16):                    # expression, val_expression
            reg, i = read_uleb(b, i)
            n, i = read_uleb(b, i)
            i += n
        elif op in (0x11, 0x15):                    # offset_extended_sf, val_offset_sf
            reg, i = read_uleb(b, i)
            v, i = read_sleb(b, i)
            off = v if op == 0x11 else None
        elif op == 0x12:                            # def_cfa_sf
            _, i = read_uleb(b, i)
            _, i = read_sleb(b, i)
        elif op == 0x13:                            # def_cfa_offset_sf
            _, i = read_sleb(b, i)
        else:
            raise SystemExit('unsupported CFA opcode %#x' % op)
        yield bytes(b[s:i]), reg, off


def pad8(b, fill=b'\0'):
    return b + fill * (-len(b) % 8)


def python_flavour(const, fs):
    """CPython: (loop symbol, program leaving the current frame Q or 0 on the
    DWARF stack above the CFA, program turning a non-zero Q into its PC)."""
    previous, instr_ptr, owner, interp, shadow, current_frame = (
        const('PYUNW_' + n) for n in
        ('previous', 'instr_ptr', 'owner', 'interp', 'shadow', 'current_frame'))
    current = [
        ('bregx', FS_BASE, fs('_Py_tss_tstate')), ('deref',),
        ('dup',), ('bra', 'attached'),
        ('drop',), ('bregx', FS_BASE, fs('_Py_tss_gilstate')), ('deref',),  # GIL released
        ('dup',), ('bra', 'attached'),
        ('skip', 'found'),                                          # no thread state: 0
        ('label', 'attached'), ('plus_uconst', current_frame), ('deref',),
        ('label', 'walk'), ('dup',), ('bra', 'nonnull'), ('skip', 'found'),
        ('label', 'nonnull'),
        ('dup',), ('plus_uconst', owner), ('deref_size', 1),
        ('const1u', interp), ('ne',), ('bra', 'found'),
        ('plus_uconst', previous), ('deref',), ('skip', 'walk'),    # over an entry frame
        ('label', 'found'),
    ]
    pc = [('plus_uconst', instr_ptr), ('deref',), ('plus_uconst', shadow + 1)]
    return '_PyEval_EvalFrameDefault', current, pc


def lua_flavour(const, fs):
    """Lua: the same three things."""
    previous, callstatus, cist_c, savedpc, shadow, base_to_from, ci = (
        const('LUAW_' + n) for n in
        ('previous', 'callstatus', 'cist_c', 'savedpc', 'shadow', 'from', 'ci'))
    if base_to_from >= 1 << 63:                     # nm prints it unsigned
        base_to_from -= 1 << 64
    current = [
        ('bregx', FS_BASE, fs('luaW_running')), ('deref',),         # the running thread
        ('dup',), ('bra', 'running'), ('skip', 'found'),            # none: 0
        ('label', 'running'), ('plus_uconst', ci), ('deref',),
        ('label', 'walk'), ('dup',), ('bra', 'nonnull'), ('skip', 'found'),
        ('label', 'nonnull'),
        ('dup',), ('plus_uconst', callstatus), ('deref_size', 4),
        ('constu', cist_c), ('and',), ('bra', 'c_function'),
        ('skip', 'found'),                                          # a Lua function
        ('label', 'c_function'),
        ('dup',), ('plus_uconst', previous), ('deref',),            # Q Qprev
        ('dup',), ('bra', 'more'),
        ('drop',),                                                  # Q is a base_ci
        ('consts', base_to_from), ('plus',), ('deref',),            # the thread below
        ('dup',), ('bra', 'below'), ('skip', 'found'),              # none: 0
        ('label', 'below'), ('plus_uconst', ci), ('deref',), ('skip', 'walk'),
        ('label', 'more'), ('swap',), ('drop',), ('skip', 'walk'),
        ('label', 'found'),
    ]
    pc = [('plus_uconst', savedpc), ('deref',), ('plus_uconst', shadow)]
    return 'luaV_execute', current, pc


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1:]
    syms = symbols(src)

    def const(name):
        if name not in syms:
            raise SystemExit('%s: no %s; is this a bytecode-keyed-unwinding build?' % (src, name))
        return syms[name][0]

    memsz, align = tls_block(src)
    tls_end = (memsz + align - 1) & -align          # the block ends at fs_base

    def fs(name):
        return const(name) - tls_end

    if 'PYUNW_previous' in syms:
        loop, current, pc = python_flavour(const, fs)
    elif 'LUAW_previous' in syms:
        loop, current, pc = lua_flavour(const, fs)
    else:
        raise SystemExit('%s: neither the patched CPython nor the patched Lua' % src)

    vaddr, offset, size = section(src, '.eh_frame')
    with open(src, 'rb') as f:
        f.seek(offset)
        eh = f.read(size)
        dvaddr, doffset, dsize = section(src, '.debug_frame')
        f.seek(doffset)
        debug_frame = f.read(dsize)

    def rule(reg, prog):
        e = bytes(assemble(prog))
        return bytes([DW_CFA_val_expression] + uleb(reg) + uleb(len(e))) + e

    new = pad8(debug_frame)
    done = []
    # The loop, and the part of it the compiler may have split off.
    for name in (loop, loop + '.cold'):
        if name not in syms:
            continue
        addr, length = syms[name]
        found = find_fde(eh, vaddr, addr)
        if found is None:
            if name == loop:
                raise SystemExit('no frame information for %s in .eh_frame' % loop)
            continue
        cie, program = found

        # The compiler's program, minus its rules for r12; note where r12 is saved.
        kept, r12_slot = [], None
        for raw, reg, off in instructions(program):
            if reg == R12:
                if off is not None:
                    r12_slot = off * cie['data_align']  # relative to the CFA
                continue
            kept.append(raw)

        ra = current + [
            ('dup',), ('bra', 'interpreted'),
            ('drop',), ('const1s', -8), ('plus',), ('deref',),      # the real return address
            ('skip', 'end'),
            ('label', 'interpreted')] + pc + [
            ('label', 'end'),
        ]
        native_r12 = ([('consts', r12_slot), ('plus',), ('deref',)] if r12_slot is not None
                      else [('breg12', 0)])
        r12 = current + [('dup',), ('bra', 'end'), ('drop',)] + native_r12 + [('label', 'end')]

        cie_offset = len(new)
        cie_body = (struct.pack('<I', 0xffffffff) + bytes([3, 0])
                    + bytes(uleb(cie['code_align']) + sleb(cie['data_align']) + uleb(cie['ra']))
                    + cie['initial'])
        cie_body += b'\0' * (-(len(cie_body) + 4) % 8)
        fde_body = (struct.pack('<IQQ', cie_offset, addr, length)
                    + rule(cie['ra'], ra) + rule(R12, r12) + b''.join(kept))
        fde_body += b'\0' * (-(len(fde_body) + 4) % 8)
        new += (struct.pack('<I', len(cie_body)) + cie_body
                + struct.pack('<I', len(fde_body)) + fde_body)
        done.append('%s (%#x, %d bytes; r12 saved at CFA%s)'
                    % (name, addr, length,
                       '%+d' % r12_slot if r12_slot is not None else ': never'))

    with tempfile.NamedTemporaryFile(suffix='.debug_frame') as tmp:
        tmp.write(new)
        tmp.flush()
        run('objcopy', '--update-section', '.debug_frame=' + tmp.name, src, dst)
    print('%s: %s now unwind%s into the interpreted frames'
          % (dst, ' and '.join(done), 's' if len(done) == 1 else ''))


if __name__ == '__main__':
    main()
