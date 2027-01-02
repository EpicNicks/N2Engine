#!/usr/bin/env bash
# Checks that external/harfbuzz and external/SheenBidi are exactly what their SHA256SUMS say (see VENDORED.md in each): every
# file's SHA-256 matches and no other file exists. Exits 1 with the differences otherwise.
# Usage: scripts/check-textshaping-vendor.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../external"
for library in harfbuzz SheenBidi; do
  (
    cd "$library"
    sha256sum --quiet -c SHA256SUMS
    if ! diff <(sed -e 's/^[0-9a-f]* [ *]//' SHA256SUMS | LC_ALL=C sort) \
              <(find . -type f ! -name SHA256SUMS ! -name VENDORED.md | sed -e 's|^\./||' | LC_ALL=C sort); then
      echo "external/$library has files that SHA256SUMS does not list (or the reverse)" >&2
      exit 1
    fi
    echo "external/$library matches SHA256SUMS ($(wc -l < SHA256SUMS | tr -d ' ') files)"
  )
done
