#!/usr/bin/env bash
# Builds and publishes a release. There is one track: every installed launcher offers the newest
# release here as an update.
#
#   bash tools/release.sh                    the next version, published on GitHub
#   bash tools/release.sh --pack VERSION     only packs into dist/VERSION, for trying out
#
# Needs blood, python, vpk and gh, and bbhost.dll and its DLLs from host/build.sh in out/bin.
# Blood keeps deep folders in .blood, so run it from a short path (`subst B: <this repository>`).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
repo=bentsignal/blood-borne
# Says which script signs files: git config blood.sign C:/path/to/sign-files.ps1
sign="$(git config --get blood.sign)" || { echo "Say what signs files: git config blood.sign PATH" >&2; exit 1; }

[[ -f out/bin/bbhost.dll ]] || { echo "Build host first: bash host/build.sh" >&2; exit 1; }
publish=yes
if [[ "${1:-}" == --pack ]]; then
  publish=no
  version="${2:?which version?}"
else
  # The FSR submodule is patched in place by the port's own build, so it does not count.
  [[ -z "$(git status --porcelain --ignore-submodules=all)" ]] || { echo "Commit everything first." >&2; exit 1; }
  [[ "$(git branch --show-current)" == blood ]] || { echo "Releases come from the blood branch." >&2; exit 1; }
  git fetch --quiet --tags fork
  last="$(git tag --list 'blood-v0.1.*' --sort=-v:refname | head -n 1)"
  last="${last:-blood-v0.1.0}"
  version="0.1.$(( ${last##*.} + 1 ))"
fi
blood check
blood test launcher
blood test prep

work="dist/$version"
[[ ! -e "$work" ]] || { echo "$work is already there." >&2; exit 1; }
mkdir -p "$work/app/game" "$work/packed" "$work/release"

blood build launcher.main -o "$work/app/BloodborneBlood.exe" --release --lto thin
python tools/finish.py "$work/app/BloodborneBlood.exe" "blood-borne" "$version" --window
blood build loader.main -o "$work/app/game/bb-blood.exe" --release --lto thin
python tools/finish.py "$work/app/game/bb-blood.exe" "blood-borne: the game" "$version"
blood build prep.main -o "$work/app/game/bb-prep.exe" --release --lto thin
python tools/finish.py "$work/app/game/bb-prep.exe" "blood-borne: preparing the game" "$version"
python tools/dlls.py out/bin "$work/app/game" "$work/app/game/"bb-{blood,prep}.exe
mkdir -p "$work/app/game/LocalChalice"
cp -- data/local_chalice/* "$work/app/game/LocalChalice/"

# Blood programs need Microsoft's C runtime, which a fresh Windows does not have.
runtime=("/c/Program Files (x86)/Microsoft Visual Studio/"*/*/VC/Redist/MSVC/*/x64/*CRT/vcruntime140.dll)
cp -- "${runtime[-1]}" "$work/app/"
cp -- "${runtime[-1]}" "$work/app/game/"
cp -- LICENSE "$work/app/LICENSE.txt"
for f in "$work/app/BloodborneBlood.exe" "$work/app/game/bb-blood.exe" "$work/app/game/bb-prep.exe" "$work/app/game/bbhost.dll"; do
  powershell -NoProfile -ExecutionPolicy Bypass -File "$sign" -NoCache -Path "$f"
done

# The package keeps its first name, or installed copies would not update. vpk signs its
# updater and the installer as it makes them; tools/sign.ps1 leaves the libraries of others alone.
vpk pack -u BloodborneBlood -v "$version" -p "$work/app" -e BloodborneBlood.exe \
  --packTitle "blood-borne" --packAuthors bentsignal -i launcher/bloodborne.ico \
  -c win -r win-x64 -o "$work/packed" --delta None --noPortable --skipVeloAppCheck --shortcuts StartMenuRoot \
  --signTemplate "powershell -NoProfile -ExecutionPolicy Bypass -File \"$(cygpath -m "$PWD/tools/sign.ps1")\" \"$sign\" {{file}}"

out="$work/release"
cp -- "$work"/packed/*Setup.exe "$out/blood-borne-Setup.exe"
cp -- "$work"/packed/*-full.nupkg "$work/packed/releases.win.json" "$out/"
for f in "$out/blood-borne-Setup.exe" "$work/app/BloodborneBlood.exe" "$work/app/game/bb-blood.exe" "$work/app/game/bb-prep.exe" "$work/app/game/bbhost.dll"; do
  powershell -NoProfile -Command "if ((Get-AuthenticodeSignature -LiteralPath '$f').Status -ne 'Valid') { exit 1 }" \
    || { echo "$f is not signed." >&2; exit 1; }
done
ls -l "$out"

if [[ $publish == yes ]]; then
  git tag "blood-v$version"
  git push --quiet fork blood "blood-v$version"
  # The installed launchers read "latest", so the release appears only once every file is there.
  gh release create "blood-v$version" "$out"/* --repo "$repo" --draft --verify-tag \
    --title "blood-borne $version" --notes-file tools/notes.md
  gh release edit "blood-v$version" --repo "$repo" --draft=false --latest
fi
