#!/usr/bin/env python3
"""Build the bundled shader list (initial_pipeline_cache.db) from phones' pipeline_cache.db files.
python -I tools/b-pipeline-seed.py SOURCE [MORE ...] OUT.db
python -I tools/b-pipeline-seed.py --check DB   (b-android.ps1 -Mode stage: versions and sizes)
python -I tools/b-pipeline-seed.py --compare SEED.db SOURCE [MORE ...]   (what a merge would add; writes nothing)

A SOURCE is a pipeline_cache.db pulled from a phone (files/Cache/pipeline_cache.db; its -wal beside it
is read too), a folder holding one, or a zip with one inside. Aurora merges
<runtime>/initial_pipeline_cache.db into the player's own list at every start (pipeline_cache.cpp
seed_pipeline_cache), so a new install builds every known shader on the Preparing shaders screen
instead of mid-battle. b-android.ps1 -Mode stage ships assets/pipeline/initial_pipeline_cache.db when
it exists (into assets/runtime, which the app unpacks to files/runtime), after --check. The list is
not in git (/assets/ is ignored); OUT.manifest.json records its sources and counts.

What keys a shader besides the game (gx populate_pipeline_config):
- the vertex loader a GPU needs (ShaderConfig.vtxInput, webgpu::g_vertexLoader). The runtime sets the
  phone's own on every seed row and hashes it again (gx project_pipeline_config), so a list recorded
  with vertex pulling fits a vertex-loader phone too. Rows differing only there are one shader here.
- Disable Fog (fog type none). The runtime takes fog away from seed rows when the player has Disable
  Fog on, but cannot give back fog a Disable Fog recording lost, so such a source is refused (none of
  its rows has fog; --allow-fog-off overrides). Battles keep many fogless rows (menus, 2D, effects):
  the Poco X6 list of 2026-12-17 has 54 of 165 with fog.
- MSAA (PipelineConfig.msaaSamples): B2H never turns it on (AuroraConfig.msaa stays 1), so rows of
  another sample count are dropped.
Float or integer TEV, texcoords and Graphics Compatibility change only the generated code, not the
key, so one list covers them all. Rows keep their own content hash (the runtime checks it on the
stored bytes before fitting the row), so nothing here needs aurora's xxh3.
aurora10 (libmain10.so, GX config version 19) skips the version 20 rows of a list made for aurora/."""
import datetime
import hashlib
import json
import re
import shutil
import sqlite3
import struct
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GX_TYPE, CLEAR_TYPE = 1, 0
# sizeof(gx::PipelineConfig) by GXPipelineConfigVersion; a new layout bumps the version, and the
# offsets below are checked again when a size is added here.
GX_CONFIG_SIZES = {20: 2768}
CLEAR_CONFIG_SIZE = 12      # sizeof(clear::PipelineConfig)
MSAA = 4                    # PipelineConfig.msaaSamples (u32), both types
FOG_TYPE = 8                # 8 + ShaderConfig.fogType
FLAGS = 10                  # 8 + the ShaderConfig bit field: lineMode 0-1, dualTex 2, fogRangeAdjust 3, vtxInput 4
VTX_INPUT = 0x10
GX_FOG_NONE = 0
MIN_ROWS_FOR_FOG_CHECK = 20

SCHEMA_SQL = '''CREATE TABLE aurora_schema(value INTEGER);
CREATE TABLE pipeline_cache (
  type INTEGER NOT NULL,
  hash INTEGER NOT NULL,
  config_version INTEGER NOT NULL,
  config_size INTEGER NOT NULL,
  config BLOB NOT NULL,
  first_frame_used INTEGER NOT NULL,
  PRIMARY KEY (type, hash)
);
CREATE INDEX pipeline_cache_load_order_idx
  ON pipeline_cache(type, config_version, first_frame_used);'''
COLS = 'type, hash, config_version, config_size, config, first_frame_used'


def header_int(rel, pattern):
    text = (ROOT / rel).read_text(encoding='utf-8')
    return int(re.search(pattern, text).group(1))


GX_VERSION = header_int('aurora/lib/gx/pipeline.hpp', r'constexpr uint32_t GXPipelineConfigVersion = (\d+);')
CLEAR_VERSION = header_int('aurora/lib/gfx/clear.hpp', r'constexpr uint32_t ClearPipelineConfigVersion = (\d+);')
SCHEMA = header_int('aurora/lib/gfx/pipeline_cache.cpp', r'constexpr int PipelineCacheSchema = (\d+);')
if GX_VERSION not in GX_CONFIG_SIZES:
    sys.exit('GXPipelineConfigVersion is %d now: add its sizeof(gx::PipelineConfig) to GX_CONFIG_SIZES in %s '
             '(and check the field offsets)' % (GX_VERSION, Path(__file__).name))
GX_CONFIG_SIZE = GX_CONFIG_SIZES[GX_VERSION]


def current(typ, version, config):
    """A row this aurora loads: its config version and size."""
    if typ == GX_TYPE:
        return version == GX_VERSION and len(config) == GX_CONFIG_SIZE
    if typ == CLEAR_TYPE:
        return version == CLEAR_VERSION and len(config) == CLEAR_CONFIG_SIZE
    return False


def msaa(config):
    return struct.unpack_from('<I', config, MSAA)[0]


def key_of(typ, config):
    """The shader a row stands for once the runtime fits it to a phone: vtxInput is the phone's own."""
    if typ != GX_TYPE:
        return (typ, bytes(config))
    b = bytearray(config)
    b[FLAGS] &= ~VTX_INPUT & 0xFF
    return (typ, bytes(b))


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def schema_of(db):
    try:
        return [v for (v,) in db.execute('SELECT value FROM aurora_schema')]
    except sqlite3.Error:
        return []


def problems(db):
    """Rows the runtime would skip: another config version or size."""
    out = []
    for typ, version, size, n in db.execute(
            'SELECT type, config_version, length(config), count(*) FROM pipeline_cache GROUP BY 1, 2, 3'):
        if typ == GX_TYPE and (version != GX_VERSION or size != GX_CONFIG_SIZE):
            out.append('%d GX rows of version %d, %d bytes (want %d, %d)' % (n, version, size, GX_VERSION,
                                                                           GX_CONFIG_SIZE))
        elif typ == CLEAR_TYPE and (version != CLEAR_VERSION or size != CLEAR_CONFIG_SIZE):
            out.append('%d clear rows of version %d, %d bytes (want %d, %d)' % (n, version, size, CLEAR_VERSION,
                                                                              CLEAR_CONFIG_SIZE))
        elif typ not in (GX_TYPE, CLEAR_TYPE):
            out.append('%d rows of unknown type %d' % (n, typ))
    return out


def check(path):
    db = sqlite3.connect('file:%s?mode=ro' % Path(path).as_posix(), uri=True)
    bad = problems(db)
    schema = schema_of(db)
    if schema != [SCHEMA]:
        bad.append('schema %s (want %d)' % (schema, SCHEMA))
    counts = dict(db.execute('SELECT type, count(*) FROM pipeline_cache GROUP BY type').fetchall())
    db.close()
    for line in bad:
        print('initial_pipeline_cache.db: ' + line)
    if bad:
        print('initial_pipeline_cache.db does not match this aurora: rebuild it with tools/b-pipeline-seed.py')
        return 1
    print('initial_pipeline_cache.db: %d GX rows (version %d), %d clear rows (version %d)'
          % (counts.get(GX_TYPE, 0), GX_VERSION, counts.get(CLEAR_TYPE, 0), CLEAR_VERSION))
    return 0


def find_db(src, work):
    """The pipeline_cache.db of a source (a .db, a folder, or a zip), copied with its -wal and -shm so
    sqlite folds the WAL in without touching the source."""
    src = Path(src)
    copy_dir = Path(tempfile.mkdtemp(dir=work))
    copy = copy_dir / 'pipeline_cache.db'
    if zipfile.is_zipfile(src):
        with zipfile.ZipFile(src) as z:
            names = [n for n in z.namelist() if n.endswith('pipeline_cache.db')]
            if not names:
                sys.exit('%s: no pipeline_cache.db in the zip' % src)
            name = min(names, key=len)
            copy.write_bytes(z.read(name))
            for suffix in ('-wal', '-shm'):
                if name + suffix in z.namelist():
                    Path(str(copy) + suffix).write_bytes(z.read(name + suffix))
        return copy
    db_path = src / 'pipeline_cache.db' if src.is_dir() else src
    if not db_path.is_file():
        sys.exit('%s: no pipeline_cache.db' % src)
    shutil.copyfile(db_path, copy)
    for suffix in ('-wal', '-shm'):
        if Path(str(db_path) + suffix).exists():
            shutil.copyfile(str(db_path) + suffix, str(copy) + suffix)
    return copy


def open_source(src, work, allow_fog_off):
    """(rows of this aurora's versions, manifest entry) of a source; refuses a Disable Fog list."""
    path = find_db(src, work)
    entry = {'source': str(src), 'sha256': sha256(path)}
    db = sqlite3.connect(path)
    schema = schema_of(db)
    if schema != [SCHEMA]:
        sys.exit('%s: pipeline cache schema %s, this aurora writes %d' % (src, schema, SCHEMA))
    rows = db.execute('SELECT %s FROM pipeline_cache' % COLS).fetchall()
    db.close()
    kept = [r for r in rows if current(r[0], r[2], r[4])]
    gx = [r for r in kept if r[0] == GX_TYPE]
    fog_rows = sum(1 for r in gx if r[4][FOG_TYPE] != GX_FOG_NONE)
    loader_rows = sum(1 for r in gx if r[4][FLAGS] & VTX_INPUT)
    entry.update(rows=len(rows), other_version=len(rows) - len(kept), gx_rows=len(gx), gx_with_fog=fog_rows,
                 gx_vertex_loader=loader_rows, clear_rows=len(kept) - len(gx))
    if not allow_fog_off and len(gx) >= MIN_ROWS_FOR_FOG_CHECK and fog_rows == 0:
        sys.exit('%s: none of its %d GX rows has fog, a Disable Fog recording: its shaders lost the fog the '
                 'game asks for. Leave it out, or pass --allow-fog-off.' % (src, len(gx)))
    return kept, entry


def build(sources, out, allow_fog_off):
    work = Path(tempfile.mkdtemp())
    opened = [open_source(s, work, allow_fog_off) for s in sources]
    out_path = Path(out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    for suffix in ('', '-wal', '-shm', '-journal'):
        p = Path(str(out_path) + suffix)
        if p.exists():
            p.unlink()
    keep = {}      # key -> row
    stats = {'rows_in': 0, 'other_version': 0, 'other_msaa': 0, 'duplicates': 0}
    for rows, entry in opened:
        stats['rows_in'] += entry['rows']
        stats['other_version'] += entry['other_version']
        for row in rows:
            typ, config = row[0], row[4]
            if msaa(config) != 1:
                stats['other_msaa'] += 1
                continue
            key = key_of(typ, config)
            plain = typ != GX_TYPE or not (config[FLAGS] & VTX_INPUT)
            old = keep.get(key)
            if old is None:
                keep[key] = row
                continue
            stats['duplicates'] += 1
            old_plain = old[0] != GX_TYPE or not (old[4][FLAGS] & VTX_INPUT)
            if plain and not old_plain:
                keep[key] = row        # the row as most phones (vertex pulling) load it
            elif plain == old_plain and row[5] < old[5]:
                keep[key] = row        # same shader: the earlier first use orders the prewarm
    db = sqlite3.connect(out_path)
    db.executescript(SCHEMA_SQL)
    db.execute('INSERT INTO aurora_schema VALUES (?)', (SCHEMA,))
    db.executemany('INSERT OR IGNORE INTO pipeline_cache (%s) VALUES (?, ?, ?, ?, ?, ?)' % COLS,
                   sorted(keep.values(), key=lambda r: (r[0], r[5], r[1])))
    db.commit()
    db.execute('VACUUM')
    left = dict(db.execute('SELECT type, count(*) FROM pipeline_cache GROUP BY type').fetchall())
    db.close()
    print('%d rows in, %d of another version or size dropped, %d with MSAA dropped, %d duplicates dropped; '
          'left %d GX, %d clear' % (stats['rows_in'], stats['other_version'], stats['other_msaa'],
                                    stats['duplicates'], left.get(GX_TYPE, 0), left.get(CLEAR_TYPE, 0)))
    manifest = {
        'built': datetime.datetime.now().isoformat(timespec='seconds'),
        'schema': SCHEMA,
        'gx_config_version': GX_VERSION,
        'clear_config_version': CLEAR_VERSION,
        'sources': [entry for _, entry in opened],
        'rows_in': stats['rows_in'],
        'dropped_other_version': stats['other_version'],
        'dropped_msaa': stats['other_msaa'],
        'dropped_duplicates': stats['duplicates'],
        'gx_rows': left.get(GX_TYPE, 0),
        'clear_rows': left.get(CLEAR_TYPE, 0),
        'sha256': sha256(out_path),
    }
    man = out_path.with_suffix('.manifest.json')
    man.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    print('wrote', out_path)
    print('manifest', man)
    return check(out_path)


def keys_of(rows):
    return {key_of(r[0], r[4]) for r in rows if msaa(r[4]) == 1}


def compare(seed, sources, allow_fog_off):
    """What merging `sources` into the bundled list `seed` would add, without writing anything."""
    work = Path(tempfile.mkdtemp())
    base_rows, _ = open_source(seed, work, True)
    base = keys_of(base_rows)
    print('%s: %d shaders' % (seed, len(base)))
    union = set()
    for src in sources:
        rows, entry = open_source(src, work, allow_fog_off)
        keys = keys_of(rows)
        new = keys - base
        union |= new
        print('%s: %d rows (%d of another version) -> %d shaders; %d already bundled, %d NEW; %d bundled ones '
              'it never used' % (src, entry['rows'], entry['other_version'], len(keys), len(keys & base), len(new),
                                 len(base - keys)))
    print('all sources together add %d shaders to the %d bundled' % (len(union), len(base)))


if __name__ == '__main__':
    args = sys.argv[1:]
    allow = '--allow-fog-off' in args
    args = [a for a in args if a != '--allow-fog-off']
    if args[:1] == ['--check'] and len(args) == 2:
        sys.exit(check(args[1]))
    if args[:1] == ['--compare'] and len(args) >= 3:
        compare(args[1], args[2:], allow)
        sys.exit(0)
    if len(args) < 2 or args[0].startswith('--'):
        sys.exit(__doc__)
    sys.exit(build(args[:-1], args[-1], allow))
