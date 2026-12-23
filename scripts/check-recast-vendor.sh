#!/usr/bin/env bash
# Checks that external/recastnavigation is exactly what its SHA256SUMS says (Recast and Detour of v1.6.0 as upstream ships
# them, see VENDORED.md there): every file's SHA-256 matches and no other file exists under the vendored folders.
# Prints one line and exits 0 when it is so; exits 1 with the differences otherwise.
# Usage: scripts/check-recast-vendor.sh
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/external/recastnavigation"
cd "$root"

sha256sum --quiet -c SHA256SUMS

listed="$(mktemp)"
present="$(mktemp)"
trap 'rm -f "$listed" "$present"' EXIT
sed -e 's/^[0-9a-f]* [ *]//' SHA256SUMS | LC_ALL=C sort > "$listed"
find Recast Detour License.txt -type f | LC_ALL=C sort > "$present"
if ! diff "$listed" "$present"; then
  echo "external/recastnavigation has files that SHA256SUMS does not list (or the reverse)" >&2
  exit 1
fi
echo "external/recastnavigation matches SHA256SUMS ($(wc -l < "$listed" | tr -d ' ') files)"
