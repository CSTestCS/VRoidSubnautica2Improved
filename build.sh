#!/bin/sh
# Builds VRoidWetness.dll into mod/ and packs the installable zip. Needs g++-mingw-w64-x86-64 and zip.
set -e
cd "$(dirname "$0")"
out=mod/Subnautica2/Binaries/Win64/ue4ss/Mods/VRoidAvatar
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -shared -static -s -o "$out/VRoidWetness.dll" src/wetness.cpp
mkdir -p dist
rm -f dist/*.zip
(cd mod && zip -qr ../dist/VRoidAvatarSubnautica-1.2.0.zip Subnautica2)
