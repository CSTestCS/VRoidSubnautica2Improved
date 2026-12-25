#!/bin/sh
# Needs g++-mingw-w64-x86-64, wine, python3 with lupa.
set -e
cd "$(dirname "$0")/.."
work=$(mktemp -d)
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -static -o "$work/test.exe" tests/test.cpp
cp mod/Subnautica2/Binaries/Win64/ue4ss/Mods/VRoidAvatar/VRoidAvatar.dll "$work"
cd "$work"
python3 "$OLDPWD/tests/thirdperson_test.py"
code=0
env -i HOME="$HOME" PATH="$PATH" WINEDEBUG=-all timeout 100 wine test.exe VRoidAvatar.dll || code=$?
echo "--- log"; cat VRoidWetness.log; echo "--- in $work"
exit $code
