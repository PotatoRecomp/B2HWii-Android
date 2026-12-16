# .b2hmod v1: mod packages for Sengoku BASARA 2 Heroes (RBSJ08)

Status: draft 1 (2026-12-16). Utage's `.sb3umod` (docs/sb3umod-spec.md in the Utage tree), with B2H's CRI AFS
archives in place of MT ARC containers. Read by the Android app (`ModPackage.java`, `ModLayer.java`,
`AfsArchive.java`); `tools/b-mod.py` makes packages and lists the archives' members.

## Principles
- **No game data in a package.** A package carries only what the modder made: new members or files, or VCDIFFs
  against the ORIGINAL Japanese disc. Every player's layer is built from their own game file.
- **Member level.** The game keeps almost everything in three CRI AFS archives at the root of the disc's `files/`:
  `linkData.afs` (944 MB, 14,241 members: text, textures, layouts), `linkDt01.afs` (1.4 GB, 407 movies) and
  `linkDt02.afs` (1.9 GB, 21,399 members). A mod replaces members; the translation patch's other members stay.
- **Checked or refused.** Every op names the SHA-1 of its source (the original disc's member or file) and of its
  result. A mismatch refuses the whole mod; nothing is half-applied.

## Container
A zip (stored or deflate), extension `.b2hmod`:

```
mod.json                 manifest (UTF-8)
payload/NNNN.bin         whole new content of a member or file
payload/NNNN.vcdiff      VCDIFF (RFC 3284, xdelta3 -e -9 -S none -A: no secondary compression, no app header)
textures/...             optional Dolphin-format texture pack (tex1_..._N.png / .dds), played like a texture mod
preview.jpg              optional, at most 512 KB, shown in mod lists
```

## mod.json
```json
{
  "format": "b2hmod",
  "format_version": 1,
  "game": "RBSJ08",
  "id": "yukimura-red",            // [a-z0-9_-]{1,40}, unique
  "name": "Yukimura in Red",
  "version": "1.0",                 // compared part by part (1.10 > 1.9)
  "author": "...",
  "description": "...",
  "license": "...",                 // optional
  "app_min": "1.3",                 // optional: oldest app version that can play it
  "bases": {"any": true, "tested": ["jp", "full@1.0"]},
  "requires": [], "conflicts": [],  // mod ids
  "files": [ ... ]
}
```

### files[]
`path` is a file at the root of the disc's `files/` (`[A-Za-z0-9_.-]{1,64}`); each path once.

**kind "afs"** (the archives; the only kind an `.afs` may take):
```json
{"path": "linkData.afs", "kind": "afs", "orig_size": 944601088, "members": [
  {"index": 1234, "member": "pl01_tex.d",           // index, name or both (both must agree on the disc)
   "op": "replace",                                  // "replace" | "patch"
   "src_size": 65536, "src_sha1": "...",             // the ORIGINAL disc's member
   "dst_size": 98304, "dst_sha1": "...",             // the result
   "payload": "payload/0000.bin"}                    // patch: a VCDIFF against the original member
]}
```
- A member is found by `index` (its place in the archive's table, from 0), or by `member`, its name in the archive's
  name table, case ignored. 60 names in `linkData.afs` belong to several members: those need `index`.
- Members are never added or removed: the game finds them by place.
- A result may be any size: the members after it move (see Applying).

**kind "file"** (any other file, e.g. `opening.bnr`, held in memory: at most 64 MB):
`"op": "patch" | "replace" | "add"`, `src_sha1` (not for add), `dst_size`, `dst_sha1`, `payload`.

## Applying (what the app does)
Inputs: the original disc (read only), the active translation patch's files (or none), the ticked mods in the
player's order. Priority, highest first: **the mods** (top of the list first), then **the translation patch**,
then **the disc**.

1. The rules first (app version, `bases`, `conflicts`, `requires`); a broken rule keeps that mod off.
2. Each op is checked against the original disc (`src_size`, `src_sha1`), its result made (payload, or VCDIFF over
   the original) and checked (`dst_size`, `dst_sha1`). A failed check refuses the mod and the build starts again
   without it.
3. Of two mods on the same member (or file), the higher one wins it.
4. An archive is laid out as the game's CRI loader reads it (found by the translation's tools, checked in
   Dolphin): it ignores the table's offsets, starts at the first member and adds each member's size rounded up to
   0x800. So the new archive is the base archive (the patch's, else the disc's) with the mods' members put in and
   every later member moved; the table gets the new offsets and sizes, the name table follows the last member
   unchanged, and the archive's `.alg` file (`<path> <start> <end>`) gets the new end.
5. The archive is never written out. The layer holds the mods' members, the new table and a piece map that the
   runtime serves as the archive (below).

### The layer
`<app data>/mod-layers/<key>/`, built again only when the key changes:
`key = sha1("b2hmod-merge-1" + base + per active mod in apply order: id "@" version ":" sha256 of the package)`,
base `jp` or `<patch id>@<version>`.

```
layer.json                     kept, refused (why), overridden_by, shared_with_patch, files, game file
files/                         Config.toml overlay_roots = ['<layer>/files', '<patch>/files'] (first wins)
files/opening.bnr              a whole file a mod changes
files/.afs/linkData.afs.map    the archive as pieces (dvd.cpp ApplyPieceMaps)
files/.afs/linkData.afs/       head.bin (the new table), <index>.bin (the mods' members), linkData.alg
```

### Piece maps
Text, one line each, numbers in decimal bytes; read by `runtime/src/hle/storage/dvd.cpp`:
```
base_size <bytes of the archive the map was made over>
size <bytes of the new archive>
piece <start> <length> base <offset in the base archive>
piece <start> <length> file <offset> <file beside the map>
also <disc file name> <file beside the map>
```
The runtime applies a map after its root's own files, over what the disc path resolves to then (the patch's
archive, else the disc's). A map whose `base_size` doesn't match (the patch changed since the layer was built)
is skipped whole, `also` files included, and the log says so. Bytes no piece covers read as zeros (the 0x800
padding). A pieced archive larger than the disc's gets its own disc range, as an overlay file larger than the
disc's does.

### Texture packs (`textures/`)
Played ahead of the player's own texture mods (the order the game gets: mod packages top first, the ticked
texture mod folders, the HD cache). Names follow Dolphin; a texture the translation changes has another name with
the patch on.

## Versioning
`format_version` 1 = this document. Readers refuse a higher one and ignore unknown fields.
