#!/usr/bin/env bash
set -euo pipefail

export PS3DEV="${PS3DEV:-/usr/local/ps3dev}"
export PSL1GHT="${PSL1GHT:-$PS3DEV}"
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"

APPID="FCH000001"
CONTENTID="UP0001-${APPID}_00-0000000000000000"

for tool in ppu-gcc ppu-strip sprxlinker make_self_npdrm sfo.py pkg.py; do
  command -v "$tool" >/dev/null || { echo "Ferramenta ausente: $tool"; exit 1; }
done

ppu-gcc -O2 -Wall -mcpu=cell \
  -I"$PSL1GHT/ppu/include" -I"$PS3DEV/portlibs/ppu/include" \
  source/main.c -o FrogChaos.elf \
  -L"$PSL1GHT/ppu/lib" -L"$PS3DEV/portlibs/ppu/lib" \
  -lrsx -lgcm_sys -lio -lsysutil -lrt -llv2 -lm

ppu-strip FrogChaos.elf -o FrogChaos_stripped.elf
sprxlinker FrogChaos_stripped.elf
rm -rf pkg
mkdir -p pkg/USRDIR
make_self_npdrm FrogChaos_stripped.elf pkg/USRDIR/EBOOT.BIN "$CONTENTID"
sfo.py --title "Frog Chaos PS3" --appid "$APPID" -f "$PS3DEV/bin/sfo.xml" pkg/PARAM.SFO
pkg.py --contentid "$CONTENTID" pkg/ FrogChaos.pkg
echo "PKG criado: FrogChaos.pkg"
