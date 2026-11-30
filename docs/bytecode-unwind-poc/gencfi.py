#!/usr/bin/env python3
"""Generate hand-crafted DWARF frame rules for the transition experiments.

The patched CPython carries its own rules, written in assembler with the
structure offsets supplied by the compiler (Python/frame_unwind.c).  This
generator produces the same kind of rules as byte strings, for the pieces that
live outside CPython: the stand-alone transition shims of pyshim.c and the
CPython-free demonstration in synthetic/.

Conventions (x86-64 DWARF register numbers):
  r12 (12) carries P, the _PyInterpreterFrame* of the frame being described.
  RA  (16) is P's PC plus 1 (unwinders look up RA-1), where a frame's PC is
           its instr_ptr + SHADOW: a parallel, never-accessed address range,
           so that a debugger planting a breakpoint at a "return address"
           cannot corrupt live bytecode.
  CFA      is synthetic for Python frames: rsp+STEP, so it rises strictly
           (gdb rejects a caller whose CFA is not above its callee's, and
           two frames with the same CFA and function).

Entry frames (owner == OWNED_BY_INTERPRETER; their instr_ptr is not bytecode)
are stepped over; when the chain runs out the trace ends (RA = 0).

Usage: gencfi.py key=value ...
  previous= instr_ptr= owner= interp=      _PyInterpreterFrame layout
  step=1 shadow=0                           see above
  tls=FSOFF:CURRENT_FRAME   P = (*(fs_base+FSOFF))->current_frame, read from
                            the thread state via DWARF register 58.  Needs
                            nothing stashed; stock gdb cannot evaluate it.
  tlsvar=OFF                P is read from a thread-local variable of the
                            shim's own module, at offset OFF in that module's
                            TLS block (DW_OP_form_tls_address)
  fmt=asm (default)         assembler macros:
                              PY_SHIM_CFI      transition rules, P at CFA-16
                              PY_SHIM_RAW      the same as raw bytes, for a
                                               hand-written .debug_frame FDE
                              PY_SHIM_TLS_CFI  transition rules, P via tls=
                              PY_BYTECODE_CFI  rules for a Python frame
                                               (used by synthetic/ only)
  fmt=c                     C string macros for inline __asm__ statements:
                              PY_SHIM_TLS_CFI_ASM, PY_SHIM_TLSVAR_CFI_ASM
"""
import sys

OP = dict(deref=0x06, const1u=0x08, const1s=0x09, constu=0x10, consts=0x11,
          dup=0x12, drop=0x13, **{'and': 0x1a},
          swap=0x16, plus=0x22, plus_uconst=0x23, bra=0x28, ne=0x2e, skip=0x2f,
          lit0=0x30, bregx=0x92, deref_size=0x94, form_tls_address=0x9b)
DW_CFA_val_expression = 0x16
REG = dict(r12=12, ra=16)
FS_BASE = 58


def uleb(v):
    out = []
    while True:
        b = v & 0x7f
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return out


def sleb(v):
    out = []
    while True:
        b = v & 0x7f
        v >>= 7
        done = (v == 0 and not b & 0x40) or (v == -1 and b & 0x40)
        out.append(b | (0 if done else 0x80))
        if done:
            return out


def encode(ins):
    op = ins[0]
    if op == 'bregx':
        return [OP[op]] + uleb(ins[1]) + sleb(ins[2])
    if op.startswith('breg'):
        return [0x70 + int(op[4:])] + sleb(ins[1])
    if op in ('plus_uconst', 'constu'):
        return [OP[op]] + uleb(ins[1])
    if op == 'consts':
        return [OP[op]] + sleb(ins[1])
    if op in ('const1u', 'const1s', 'deref_size'):
        return [OP[op], ins[1] & 0xff]
    return [OP[op]]


def assemble(prog):
    """prog: list of ('label', name) | (opname, *operands); resolves branches."""
    def size(ins):
        if ins[0] == 'label':
            return 0
        return 3 if ins[0] in ('bra', 'skip') else len(encode(ins))
    labels, pos = {}, 0
    for ins in prog:
        if ins[0] == 'label':
            assert ins[1] not in labels, ins[1]
            labels[ins[1]] = pos
        pos += size(ins)
    out = []
    for ins in prog:
        if ins[0] == 'label':
            continue
        if ins[0] in ('bra', 'skip'):
            rel = labels[ins[1]] - (len(out) + 3)
            out += [OP[ins[0]], rel & 0xff, (rel >> 8) & 0xff]
        else:
            out += encode(ins)
    return out


class Rules:
    def __init__(self, a):
        self.previous, self.instr_ptr, self.owner, self.interp, self.step, self.shadow = (
            int(a[k], 0) for k in ('previous', 'instr_ptr', 'owner', 'interp', 'step', 'shadow'))

    def walk(self, start, tail):
        """START leaves a candidate frame Q on the stack.  Step over entry
        frames, then run TAIL with the real frame (or NULL) on top."""
        return assemble(list(start) + [
            ('label', 'loop'), ('dup',), ('bra', 'nonnull'), ('skip', 'py'),
            ('label', 'nonnull'),
            ('dup',), ('plus_uconst', self.owner), ('deref_size', 1),
            ('const1u', self.interp), ('ne',), ('bra', 'py'),
            ('plus_uconst', self.previous), ('deref',), ('skip', 'loop'),
            ('label', 'py')] + list(tail))

    def to_pc(self):
        """Q on top -> (Q ? Q->instr_ptr + SHADOW + 1 : 0)"""
        return [('dup',), ('bra', 'have'), ('skip', 'done'),
                ('label', 'have'), ('plus_uconst', self.instr_ptr), ('deref',),
                ('plus_uconst', self.shadow + 1), ('label', 'done')]

    def registers(self, start):
        """The r12 and RA rules (DW_CFA_val_expression), as byte lists."""
        out = []
        for reg, tail in (('r12', []), ('ra', self.to_pc())):
            e = self.walk(start, tail)
            out.append([DW_CFA_val_expression] + uleb(REG[reg]) + uleb(len(e)) + e)
        return out

    def bytecode(self):
        """Rules for a PC that is a Python frame's, as assembler lines."""
        from_frame = [('breg12', self.previous), ('deref',)]         # P->previous
        return (['.cfi_def_cfa rsp, %d' % self.step]
                + [escape(r) for r in self.registers(from_frame)])


def escape(b, directive='.cfi_escape'):
    return directive + ' ' + ','.join('0x%02x' % x for x in b)


def main():
    a = dict(step='1', shadow='0', tls='', tlsvar='', fmt='asm')
    a.update(kv.split('=', 1) for kv in sys.argv[1:])
    r = Rules(a)

    shim = r.registers([('const1s', -16), ('plus',), ('deref',)])    # *(CFA-16)
    tls = tlsvar = None
    if a['tls']:
        fsoff, cur = (int(x, 0) for x in a['tls'].split(':'))
        tls = r.registers([('bregx', FS_BASE, fsoff), ('deref',),
                           ('plus_uconst', cur), ('deref',)])
    if a['tlsvar']:
        tlsvar = r.registers([('lit0',), ('plus_uconst', int(a['tlsvar'], 0)),
                              ('form_tls_address',), ('deref',)])

    def macro(name, lines):
        print('.macro %s' % name)
        print('\n'.join('    ' + line for line in lines))
        print('.endm')

    def define(name, lines):
        print('#define %s \\' % name)
        print(' \\\n'.join('    "    %s\\n"' % line for line in lines))

    print('/* generated by gencfi.py %s */' % ' '.join(sys.argv[1:]))
    if a['fmt'] == 'asm':
        macro('PY_SHIM_CFI', [escape(x) for x in shim])
        macro('PY_SHIM_RAW', [escape(x, '.byte') for x in shim])
        if tls:
            macro('PY_SHIM_TLS_CFI', [escape(x) for x in tls])
        macro('PY_BYTECODE_CFI', r.bytecode())
    elif a['fmt'] == 'c':
        if tls:
            define('PY_SHIM_TLS_CFI_ASM', [escape(x) for x in tls])
        if tlsvar:
            define('PY_SHIM_TLSVAR_CFI_ASM', [escape(x) for x in tlsvar])
    else:
        sys.exit('unknown fmt=%s' % a['fmt'])


if __name__ == '__main__':
    main()
