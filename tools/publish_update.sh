#!/bin/sh
# Publishes out/okos-update-<version>.tar.gz to the repo's "updates" branch, where installed okOS
# systems look (okos-update reads https://raw.githubusercontent.com/0kcyb0rg/okos/updates/latest.txt).
# The branch only ever holds the newest bundle, so the repo doesn't grow with every release.
#   tools/publish_update.sh [out_dir]
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$HERE/out}
[ -f "$OUT/latest.txt" ] || { echo "no $OUT/latest.txt - run ./build_iso.sh image first" >&2; exit 1; }
F=$(sed -n 's/^file //p' "$OUT/latest.txt"); V=$(sed -n 's/^version //p' "$OUT/latest.txt")
T=$(mktemp -d)
cp "$OUT/latest.txt" "$OUT/$F" "$OUT/$F.sha256" "$T/"
cp "$HERE/tools/u.sh" "$T/u"   # curl -L raw.githubusercontent.com/0kcyb0rg/okos/updates/u | sudo sh
printf '# okOS updates\n\nokOS %s. Installed systems read latest.txt from here; see the main branch README.\n' "$V" > "$T/README.md"
cd "$T"
git init -q -b updates
git add -A
git -c user.name="${GIT_NAME:-okOS}" -c user.email="${GIT_EMAIL:-noreply@okcyborg.com}" commit -q -m "okOS $V update"
git push -f "$(git -C "$HERE" remote get-url origin)" updates:updates
rm -rf "$T"
echo "published okOS $V"
