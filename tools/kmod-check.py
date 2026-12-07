#!/usr/bin/env python3
"""tools/kmod-check.py SYMVERS MODULE.ko STOCK.ko…: is a module we built loadable on the Basic 2024 (2026-11-28)?

MODVERSIONS=y: the kernel refuses a module whose CRC for any symbol it uses differs from the kernel's own.
We have no copy of the kernel's CRCs, only the ones Amazon's five modules carry (lib/modules/.../extra, ~470).
Checks: (1) every CRC in our Module.symvers that a stock module also carries is the same (our kernel build
matches theirs); (2) every symbol MODULE.ko uses is in Module.symvers with that CRC; (3) the vermagic is the
same. Exit 1 on a mismatch. Says which of MODULE's symbols no stock module vouches for (they rest on (1)).
"""
import struct
import sys


def sections(path):
    d = open(path, 'rb').read()
    shoff, = struct.unpack_from('<I', d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', d, 0x2e)
    sh = [struct.unpack_from('<IIIIIIIIII', d, shoff + i * shentsize) for i in range(shnum)]
    st = sh[shstrndx]
    names = d[st[4]:st[4] + st[5]]
    out = {}
    for s in sh:
        n = names[s[0]:names.index(b'\0', s[0])].decode()
        out[n] = d[s[4]:s[4] + s[5]]
    return out


def versions(path):
    b = sections(path).get('__versions', b'')
    return {b[i + 4:i + 64].split(b'\0')[0].decode(): struct.unpack_from('<I', b, i)[0] for i in range(0, len(b), 64)}


def vermagic(path):
    for x in sections(path).get('.modinfo', b'').split(b'\0'):
        if x.startswith(b'vermagic='):
            return x[9:].decode()


def main():
    symvers_path, mod, stock = sys.argv[1], sys.argv[2], sys.argv[3:]
    symvers = {}
    for line in open(symvers_path):
        f = line.split('\t')
        symvers[f[1]] = int(f[0], 16)
    vouched = {}
    for s in stock:
        vouched.update(versions(s))
    bad = 0
    same = sum(1 for k, v in vouched.items() if symvers.get(k) == v)
    for k, v in sorted(vouched.items()):
        if k in symvers and symvers[k] != v:
            print(f'kmod-check: {k}: our kernel 0x{symvers[k]:08x}, Amazon\'s 0x{v:08x}')
            bad += 1
    missing = [k for k in vouched if k not in symvers]
    uses = versions(mod)
    for k, v in sorted(uses.items()):
        if symvers.get(k) != v:
            print(f'kmod-check: {mod} uses {k} 0x{v:08x}, Module.symvers has {symvers.get(k)}')
            bad += 1
    vm, svm = vermagic(mod), vermagic(stock[0])
    if vm != svm:
        print(f'kmod-check: vermagic "{vm}", the stock modules "{svm}"')
        bad += 1
    unvouched = sorted(k for k in uses if k not in vouched and k != 'module_layout')
    print(f'kmod-check: {mod}: {len(uses)} symbols; kernel CRCs agree with Amazon\'s on {same} of '
          f'{len(vouched)} (the other {len(missing)}: exported by Amazon\'s modules themselves, e.g. {" ".join(sorted(missing)[:3])}); '
          f'{"OK" if not bad else f"{bad} PROBLEMS"}')
    if unvouched:
        print(f'kmod-check: no stock module uses (they rest on the kernel matching): {" ".join(unvouched)}')
    if 'module_layout' in uses and 'module_layout' in vouched and uses['module_layout'] == vouched['module_layout']:
        print('kmod-check: module_layout (struct module and friends) matches Amazon\'s')
    sys.exit(1 if bad else 0)


main()
