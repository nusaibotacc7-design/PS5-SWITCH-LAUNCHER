"""Read-only structural checks of the NRO, its RomFS and embedded ExeFS."""
from pathlib import Path
import sys, struct, json, hashlib

def check(ok, label):
    if not ok:
        raise ValueError(label)

def check_home_resources(meta):
    # This SystemApplet shares the standard kernel resources. The dedicated
    # 4 MiB NX applet region is exclusive and must stay available to others.
    check(len(meta) >= 0x80 and meta[:4] == b'META', 'NPDM header')
    acid, length = struct.unpack_from('<II', meta, 0x78)
    check(length >= 0x240 and acid+length <= len(meta), 'ACID range')
    check(meta[acid+0x200:acid+0x204] == b'ACID', 'ACID magic')
    pool = (struct.unpack_from('<I', meta, acid+0x20c)[0] >> 2) & 3
    check(pool == 1, 'HOME requires applet pool')
    size, = struct.unpack_from('<I', meta, 0x14)
    check(size == 0, f'HOME requires default system resources, got {size} bytes')

def inspect(b, export=None):
    check(b[16:20] == b'NRO0', 'NRO magic')
    start, size = struct.unpack_from('<II', b, 32)
    aset, = struct.unpack_from('<I', b, 24)
    check(b[aset:aset+4] == b'ASET' and start+size <= aset, 'NRO size')
    offset, length = struct.unpack_from('<QQ', b, aset+40)
    fs = b[aset+offset:]
    check(len(fs) == length, 'RomFS length')
    header = struct.unpack_from('<10Q',fs)
    table, count, data = header[7:]
    check(table + count <= length, 'RomFS table')
    files = {}
    i = table
    while i < table+count:
        parent, sibling, offset, size_f, link, n = struct.unpack_from('<IIQQII',fs,i)
        name = fs[i+32:i+32+n].decode()
        check(data+offset+size_f <= length and name not in files, 'RomFS entry')
        files[name] = fs[data+offset:data+offset+size_f]
        i += 32 + ((n+3) & ~3)
    check(files['ps5launcher.id'].strip() == b'PS5Launcher-1.0.6', 'marker')
    check(json.loads(files['toolbox.json'])['tid'] == '0100000000001000', 'title')
    p = files['exefs.nsp']
    magic, num, strings = struct.unpack_from('<4sII',p)
    check(magic == b'PFS0' and num == 2, 'PFS0')
    names = 16 + 24*num
    base = names + strings
    parts = {}
    for i in range(num):
        off, sz, key = struct.unpack_from('<QQI',p,16+24*i)
        name = p[names+key:base].split(b'\0')[0]
        check(base+off+sz <= len(p), 'ExeFS size')
        parts[name] = p[base+off:base+off+sz]
    check(parts[b'main'][:4] == b'NSO0', 'NSO')
    meta = parts[b'main.npdm']
    check(meta[:4] == b'META' and b'nvdrv:a' in meta, 'metadata')
    check_home_resources(meta)
    aci = meta.index(b'ACI0')
    check(struct.unpack_from('<Q',meta,aci+16)[0] == 0x0100000000001000, 'program')
    used = {(v>>5)&65535 for (v,) in struct.iter_unpack('<I',b[start:start+size])
            if v & 0xffe0001f == 0xd4000001}
    for tag, shift in [(aci,0),(meta.index(b'ACID'),512)]:
        off, n = struct.unpack_from('<II',meta,tag+48)
        caps = struct.unpack_from('<%dI'%(n//4),meta,tag-shift+off)
        check((2<<14)|8191 in caps, 'applet type')
        allowed = {24*(v>>29)+i for v in caps if v&31 == 15
                   for i in range(24) if v & (32<<i)}
        check(used <= allowed, 'missing SVC IDs: '+str(used-allowed))
    print('NRO',len(b),'ExeFS',len(p),'SVC',len(used),'SHA256',hashlib.sha256(b).hexdigest())
    if export is not None:
        export.update({k: files[k] for k in ("exefs.nsp", "ps5launcher.id", "toolbox.json")})
    return meta

if __name__ == '__main__':
    inspect(Path(sys.argv[1]).read_bytes())
