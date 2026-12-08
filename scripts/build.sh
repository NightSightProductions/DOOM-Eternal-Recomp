#!/bin/bash
#
# Builds "DOOM Eternal.app" from YOUR copy of DOOM Eternal (Windows version, from Steam or GOG). Nothing from the game is
# stored in this repository; everything is generated locally from your install, and the app reads the game data
# from your install at run time.
#
# Usage: scripts/build.sh [path/to/DOOMEternal]   (the folder with DOOMEternalx64vk.exe)
#
# Progress lines start with "==> [n/6]" so an installer can follow along.

set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
die() { echo "error: $*" >&2; exit 1; }
step() { echo "==> [$1/6] $2"; }

# The game folder: the argument, else Mac Steam's library, then the usual Steam and GOG locations inside CrossOver
# and Whisky bottles (Windows Steam, GOG's offline installer, GOG Galaxy).
FOLDER="DOOMEternal"
find_game() {
    local c b
    c="$HOME/Library/Application Support/Steam/steamapps/common/$FOLDER"
    [[ -f "$c/DOOMEternalx64vk.exe" ]] && { echo "$c"; return; }
    for b in "$HOME/Library/Application Support/CrossOver/Bottles/"*/drive_c \
             "$HOME/Library/Containers/com.isaacmarovitz.Whisky/Bottles/"*/drive_c; do
        for c in \
            "$b/Program Files (x86)/Steam/steamapps/common/$FOLDER" \
            "$b/GOG Games/DOOM"* \
            "$b/Program Files (x86)/GOG Galaxy/Games/DOOM"*; do
            [[ -f "$c/DOOMEternalx64vk.exe" ]] && { echo "$c"; return; }
        done
    done
}
GAME="${1:-$(find_game)}"
[[ -n "$GAME" ]] || die "the game was not found. Pass the folder that contains DOOMEternalx64vk.exe"

# The releases this project is written against: the Steam and GOG builds of DOOMEternalx64vk.exe (both plain: no
# SteamStub, no Denuvo) are different builds of the same code, and each release ships its own builds of the three
# code DLLs. The Makefile picks the addresses in tools/native*.txt and tools/patches*.txt by the same exe hashes.
#               DOOMEternalx64vk.exe, oo2core_8_win64.dll, bink2w64.dll, PartyWin.dll
SHA_STEAM=(69dc13e88d1c19133ead7950dc64ebcbd4a5a3f6bd6f9c336ebffe56df6a1c11
           11ba96139174b206c38c36f177ed88991cef4f68aee3e81cda106210bcfbe18d
           03b105a43ba8b492f07e98c5106c731abee6cfef0587da132784b4cbc20d439b
           bf6f74bdb18ae2a1c800c38339195d17980f4c3ba26c3fecfed3b419969c59ee)
SHA_GOG=(998c2d64f51259a1b30cfcd1e24f8c809808b562428d25a0f03b1dd1a16ff43c
         2177af8771ef189d311056505d3614f41c63f3d167d9e19815dd022282c15fa0
         ab4b0358db00648a80c6d4a5903a935e4db00c9b1da4bcf352db0513a96e9306
         d54c0ff54346ce6aaea818f616c63a9871b2b99a3de6a6fdb14c2c11b999e394)

step 1 "Checking requirements"
for t in clang make python3 codesign ar; do
    command -v "$t" >/dev/null 2>&1 || die "'$t' was not found. Install Apple's Command Line Tools: xcode-select --install"
done
[[ "$(uname -m)" == "arm64" ]] || die "this build targets Apple Silicon Macs"

step 2 "Verifying your copy of the game"
FILES=(DOOMEternalx64vk.exe oo2core_8_win64.dll bink2w64.dll PartyWin.dll)
for f in "${FILES[@]}"; do
    [[ -f "$GAME/$f" ]] || die "$f was not found in: $GAME"
done
sha_of() { shasum -a 256 "$GAME/$1" | awk '{print $1}'; }
unsupported() { die "$1 is not from the supported Steam or GOG release (SHA-256 $2). Make sure the game is fully updated and not modified."; }
sha="$(sha_of DOOMEternalx64vk.exe)"
case "$sha" in
    "${SHA_STEAM[0]}") EDITION=steam; WANT=("${SHA_STEAM[@]}") ;;
    "${SHA_GOG[0]}")   EDITION=gog;   WANT=("${SHA_GOG[@]}") ;;
    *) unsupported DOOMEternalx64vk.exe "$sha" ;;
esac
export EDITION   # the Makefile's native replacements and patches for this release
echo "    the $EDITION release"
for i in 1 2 3; do
    sha="$(sha_of "${FILES[$i]}")"; [[ "$sha" == "${WANT[$i]}" ]] || unsupported "${FILES[$i]}" "$sha"
done

step 3 "Preparing the translator"
[[ -x "$ROOT/.venv/bin/python" ]] || python3 -m venv "$ROOT/.venv"
"$ROOT/.venv/bin/python" -m pip install --quiet --disable-pip-version-check "capstone==5.0.6" "lief==0.16.6"

cd "$ROOT"
mkdir -p build
ln -sf "$GAME/DOOMEternalx64vk.exe" orig.exe
ln -sf "$GAME/oo2core_8_win64.dll" orig_oodle.dll
ln -sf "$GAME/bink2w64.dll" orig_bink.dll
ln -sf "$GAME/PartyWin.dll" orig_party.dll

step 4 "Translating the game's code to C"
make -s gen
make -s gen-dll
make -s gen-bink
make -s gen-party

step 5 "Compiling (this takes a while)"
make -s -j"$(sysctl -n hw.ncpu)" boot

step 6 "Converting the shaders and packaging the app"
mkdir -p "$HOME/Library/Application Support/doom-eternal-recomp"
printf '%s\n' "$GAME" > "$HOME/Library/Application Support/doom-eternal-recomp/game-dir.txt"
# The game's shaders become Metal ones on this Mac, from this copy of the game. The engine itself hands them over:
# the game is started once without any (nothing is drawn: a black window for a minute or so) and ends by itself when
# it has created them all. Then SPIRV-Cross converts them (the installer brings it: prebuilt/spirv-cross; else the
# Vulkan SDK's or one on the PATH), and they are compiled by Apple's Metal compiler when Xcode provides it, else by
# macOS when the app first runs.
XC=""; [[ -x "$ROOT/prebuilt/spirv-cross" ]] && XC="$ROOT/prebuilt/spirv-cross"
if [[ ! -f build/shaders/manifest.txt && ! -f build/shaders/source/manifest.txt ]]; then
    SPIRV="$ROOT/build/spirv"
    if ! ls "$SPIRV"/*.spv >/dev/null 2>&1; then
        echo "Starting the game once to collect its shaders (a black window: it closes by itself)"
        rc=0; RT_RN_SHADER_CAPTURE="$SPIRV" build/boot >/dev/null 2>&1 || rc=$?
        ls "$SPIRV"/*.spv >/dev/null 2>&1 || die "the game's shaders could not be collected (the game ended with status $rc; see ~/Library/Logs/DOOMEternal-recomp.log). For the Steam release, Steam has to be running and signed in to the account that owns the game."
        [[ $rc -eq 0 ]] || echo "note: the capture run ended with status $rc; continuing with $(ls "$SPIRV"/*.spv | wc -l | tr -d ' ') shaders"
    fi
    make -s shaders SPIRV_DIR="$SPIRV" SPIRV_CROSS="$XC"
fi
make -s app SPIRV_CROSS="$XC"
# (Metal source: compiled now, so the first launch does not wait for it)
if [[ -d "build/DOOM Eternal.app/Contents/Resources/shaders_msl" ]]; then
    RT_RN_COMPILE_SHADERS=1 "build/DOOM Eternal.app/Contents/MacOS/DOOMEternal" >/dev/null 2>&1 || echo "note: the shaders will be compiled when the game first starts"
fi
echo "Built: $ROOT/build/DOOM Eternal.app"
