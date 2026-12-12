#!/usr/bin/env python3
"""Report image sizes against the 1 MB (1M64) flash budget and the OTA paths.

OTA on the ESP8266 is copy-based: the new image is staged in the free space after
the running sketch, then eboot copies (and, for .gz, decompresses) it to 0x0.
So running image + staged upload must fit in the sketch area.
"""
import os, sys

SECTOR = 4096
SKETCH_AREA = 0xEB000          # 0x0 .. LittleFS start (eboot + app + OTA staging)

def up(n): return (n + SECTOR - 1) // SECTOR * SECTOR
def kb(n): return '%6.1f KB' % (n / 1024)

full, mini = sys.argv[1:3]
sz = {p: os.path.getsize(p) for p in (full, mini, full + '.gz', mini + '.gz') if os.path.exists(p)}
print('Flash layout 1 MB: sketch area %s | LittleFS 64 KB | EEPROM/RF cal/SDK Wi-Fi 20 KB' % kb(SKETCH_AREA))
for p, n in sz.items():
    print('%-26s %s' % (os.path.basename(p), kb(n)))
F, M = up(sz[full]), up(sz[mini])
Fgz = up(sz.get(full + '.gz', sz[full]))
ok = True
def check(label, running, staged):
    global ok
    fits = running + staged <= SKETCH_AREA
    ok &= fits or 'two-step' not in label
    print('%-40s %-3s (free after: %s)' % (label, 'yes' if fits else 'NO', kb(SKETCH_AREA - running - staged)))
check('One-step OTA, full -> full .bin', F, F)
check('One-step OTA, full -> full .bin.gz', F, Fgz)
check('two-step 1: full -> minimal', F, M)
check('two-step 2: minimal -> full .bin', M, F)
print('Max full image (two-step, .bin):           %s' % kb(SKETCH_AREA - M))
if not ok: sys.exit(1)
