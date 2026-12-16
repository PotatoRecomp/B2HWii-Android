"""Mod packages (.b2hmod, tools/b-mod.md) for the app's Mods page: list an archive's members, take one out to
edit, and make a package from edited members, files and a texture pack. Every op is checked against the original
disc's files (the extracted files/ folder: Dolphin > Properties > Filesystem > Extract, or wiiiso.py).

  python -I tools/b-mod.py list FILES/linkData.afs [--find TEXT]
  python -I tools/b-mod.py extract FILES/linkData.afs MEMBER OUT          (MEMBER: index, or name if unique)
  python -I tools/b-mod.py make --disc FILES --id ID --name NAME [--version V] [--author A] [--description D]
         [--member linkData.afs:MEMBER=NEW ...] [--file opening.bnr=NEW ...] [--textures DIR] [--preview JPG]
         OUT.b2hmod

Members are put in whole ("replace"). A VCDIFF ("patch", smaller for a small change to a large member) can be
made with xdelta3 -e -9 -S none -A -s ORIGINAL NEW OUT.vcdiff and listed by hand; the app reads both.
"""
import hashlib
import json
import os
import struct
import sys
import zipfile

GAME = 'RBSJ08'


def table(path):
    """(offsets, sizes, names) of an AFS archive."""
    with open(path, 'rb') as f:
        head = f.read(8)
        if head[:4] != b'AFS\0':
            raise SystemExit(path + ': not an AFS archive')
        count = struct.unpack_from('<I', head, 4)[0]
        raw = f.read(8 * count + 8)
        toc = [struct.unpack_from('<II', raw, 8 * i) for i in range(count)]
        nt_off, nt_size = struct.unpack_from('<II', raw, 8 * count)
        names = [''] * count
        if nt_off and nt_size >= 48 * count:
            f.seek(nt_off)
            nt = f.read(48 * count)
            names = [nt[48 * i:48 * i + 32].split(b'\0', 1)[0].decode('latin1') for i in range(count)]
    return [o for o, _ in toc], [s for _, s in toc], names


def member_index(path, spec, names):
    if spec.isdigit():
        index = int(spec)
        if index >= len(names):
            raise SystemExit('%s has %d members, no #%d' % (path, len(names), index))
        return index
    found = [i for i, n in enumerate(names) if n.lower() == spec.lower()]
    if not found:
        raise SystemExit('%s has no member named %s' % (path, spec))
    if len(found) > 1:
        raise SystemExit('%s: %d members are named %s (%s): give the index' % (path, len(found), spec, found))
    return found[0]


def read_member(path, offsets, sizes, index):
    with open(path, 'rb') as f:
        f.seek(offsets[index])
        return f.read(sizes[index])


def sha1(data):
    return hashlib.sha1(data).hexdigest()


def cmd_list(args):
    path = args[0]
    find = args[args.index('--find') + 1].lower() if '--find' in args else None
    offsets, sizes, names = table(path)
    for i, (o, s, n) in enumerate(zip(offsets, sizes, names)):
        if find is None or find in n.lower():
            print('%6d  %10d  %s' % (i, s, n))


def cmd_extract(args):
    path, spec, out = args
    offsets, sizes, names = table(path)
    index = member_index(path, spec, names)
    data = read_member(path, offsets, sizes, index)
    open(out, 'wb').write(data)
    print('#%d %s: %d bytes -> %s' % (index, names[index], len(data), out))


def cmd_make(args):
    opts = {'member': [], 'file': []}
    out = None
    i = 0
    while i < len(args):
        a = args[i]
        if a.startswith('--'):
            key = a[2:]
            value = args[i + 1]
            if key in opts:
                opts[key].append(value)
            else:
                opts[key] = value
            i += 2
        else:
            out = a
            i += 1
    disc = opts.get('disc')
    if not disc or not out or 'id' not in opts or 'name' not in opts:
        raise SystemExit(__doc__)
    manifest = {'format': 'b2hmod', 'format_version': 1, 'game': GAME, 'id': opts['id'], 'name': opts['name'],
                'version': opts.get('version', '1.0'), 'author': opts.get('author', ''),
                'description': opts.get('description', ''), 'files': []}
    payloads = []
    archives = {}
    for spec in opts['member']:
        where, new = spec.split('=', 1)
        archive, member = where.split(':', 1)
        path = os.path.join(disc, archive)
        offsets, sizes, names = table(path)
        index = member_index(path, member, names)
        original = read_member(path, offsets, sizes, index)
        data = open(new, 'rb').read()
        name = 'payload/%04d.bin' % len(payloads)
        payloads.append((name, data))
        entry = archives.get(archive)
        if entry is None:
            entry = archives[archive] = {'path': archive, 'kind': 'afs', 'orig_size': os.path.getsize(path), 'members': []}
            manifest['files'].append(entry)
        op = {'index': index, 'op': 'replace', 'src_size': len(original), 'src_sha1': sha1(original),
              'dst_size': len(data), 'dst_sha1': sha1(data), 'payload': name}
        if names[index] and sum(1 for n in names if n.lower() == names[index].lower()) == 1:
            op['member'] = names[index]
        entry['members'].append(op)
    for spec in opts['file']:
        target, new = spec.split('=', 1)
        path = os.path.join(disc, target)
        data = open(new, 'rb').read()
        name = 'payload/%04d.bin' % len(payloads)
        payloads.append((name, data))
        if os.path.isfile(path):
            original = open(path, 'rb').read()
            manifest['files'].append({'path': target, 'kind': 'file', 'orig_size': len(original), 'op': 'replace',
                                      'src_sha1': sha1(original), 'dst_size': len(data), 'dst_sha1': sha1(data),
                                      'payload': name})
        else:
            manifest['files'].append({'path': target, 'kind': 'file', 'op': 'add', 'dst_size': len(data),
                                      'dst_sha1': sha1(data), 'payload': name})
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('mod.json', json.dumps(manifest, indent=1, ensure_ascii=False))
        for name, data in payloads:
            z.writestr(name, data)
        textures = opts.get('textures')
        if textures:
            for root, _, files in os.walk(textures):
                for f in files:
                    full = os.path.join(root, f)
                    rel = os.path.relpath(full, textures).replace('\\', '/')
                    z.write(full, 'textures/' + rel)
        if opts.get('preview'):
            z.write(opts['preview'], 'preview.jpg')
    print('%s: %d members, %d files%s' % (out, len(opts['member']), len(opts['file']),
                                         ', textures' if opts.get('textures') else ''))


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ('list', 'extract', 'make'):
        raise SystemExit(__doc__)
    {'list': cmd_list, 'extract': cmd_extract, 'make': cmd_make}[sys.argv[1]](sys.argv[2:])


if __name__ == '__main__':
    main()
