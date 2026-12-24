"""Validate the real nested NPDM and prove the check rejects bad variants."""
from pathlib import Path
import struct
import sys

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from check_nro import inspect, check_home_resources

meta=inspect(Path(sys.argv[1]).read_bytes())
acid=struct.unpack_from('<I',meta,0x78)[0]
for offset,value,expected in [
    (0x14, 16*1024*1024, 'default system resources'),
    (0x14,  4*1024*1024, 'default system resources'),
    (acid+0x20c, 9, 'applet pool'),
    (0x78, 0xffffffff, 'ACID range')
]:
    mutated=bytearray(meta)
    struct.pack_into('<I',mutated,offset,value)
    try:
        check_home_resources(mutated)
    except ValueError as err:
        if expected not in str(err):
            raise
    else:
        raise RuntimeError(f'validator accepted {offset:x}={value:x}')
print('HOME: default system resources, applet pool, 4 negative tests passed')
