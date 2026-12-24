"""Run from the repository root after make. No SD card is accessed."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from check_nro import inspect

nro = Path('PS5Launcher.nro').read_bytes()
home = {}
inspect(nro, home)
with ZipFile('PS5Launcher-Switch.zip','w',ZIP_DEFLATED) as z:
    z.writestr('SDCard/', b'')
    z.writestr('SDCard/switch/PS5Launcher/PS5Launcher.nro', nro)
    z.write('LEIA-ME.txt')
    z.write("TROCA-SEGURA.txt")
    for name, data in home.items():
        z.writestr("HOME-OPCIONAL/0100000000001000/" + name, data)
