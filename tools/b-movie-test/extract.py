#!/usr/bin/env python3
"""Copies translated functions verbatim out of the generated shards, for tools/b-movie-test:
    python3 -I extract.py SHARD_DIR OUT.inc ADDR...
Each function is the text from its '#line 1 "func_ADDR.cpp"' marker to the next function's, its #include and
#line lines dropped. Fails when one is missing, so a retranslation that renames or merges one is noticed."""
import pathlib
import sys

shard_dir, out, addrs = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), [a.upper() for a in sys.argv[3:]]
found = {}
for path in sorted(shard_dir.glob('shard_*.cpp')):
    text = path.read_text(encoding='utf-8', errors='replace')
    for addr in addrs:
        if addr in found:
            continue
        marker = '#line 1 "func_%s.cpp"' % addr
        start = text.find(marker)
        if start < 0:
            continue
        ends = [i for i in (text.find('// RECOMP_GUEST_ABI', start), text.find('#line 1 "', start + len(marker)))
                if i >= 0]
        body = text[start:min(ends) if ends else len(text)]
        lines = [l for l in body.split('\n') if not l.startswith('#include') and not l.startswith('#line')]
        found[addr] = (path.name, '\n'.join(lines))
missing = [a for a in addrs if a not in found]
if missing:
    sys.exit('extract.py: not in %s: %s' % (shard_dir, ' '.join(missing)))
with out.open('w', encoding='utf-8') as f:
    f.write('// Translated functions verbatim from %s (tools/b-movie-test/extract.py); generated, do not edit.\n'
            % shard_dir)
    for addr in addrs:  # the shards' traits headers declare their callees
        f.write('extern "C" void func_%s(CpuContext* ctx);\n' % addr)
    for addr in addrs:
        f.write('\n// func_%s from %s\n' % (addr, found[addr][0]))
        f.write(found[addr][1])
        f.write('\n')
    f.write('\nstruct TranslatedEntry { uint32_t address; void (*entry)(CpuContext*); };\n')
    f.write('static const TranslatedEntry kTranslatedEntries[] = {\n')
    for addr in addrs:
        f.write('    {0x%su, &func_%s},\n' % (addr, addr))
    f.write('};\n')
print('extract.py: %d functions -> %s' % (len(addrs), out))
