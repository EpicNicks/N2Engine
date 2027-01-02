# HarfBuzz, vendored

| | |
|---|---|
| Upstream | https://github.com/harfbuzz/harfbuzz |
| Version | 15.2.0 (tag `15.2.0`, released 2026-11-19) |
| Commit | `ed51d202cfd0c29372d3ee056eb0dc715688a410` |
| Vendored on | 2027-01-01 |
| Licence | "Old MIT" (the file `COPYING`, unchanged) |

- `src/`: `harfbuzz.cc`, which is the whole library as one file, and every file it includes, byte for byte. Nothing else of
  upstream's `src/` is here: no subsetter, no command-line tools, no ICU, GLib or platform back ends.
- `SHA256SUMS`: the SHA-256 of each file. `scripts/check-textshaping-vendor.sh` checks it, and that no other file exists.
- What is compiled is chosen in `cmake/textshaping/n2-harfbuzz-config.h`.

**Local patches:** none.

**Upgrading:** copy `harfbuzz.cc` and what `g++ -MM` and its `#include` lines list from the new tag, regenerate `SHA256SUMS`, and
update this file and `THIRD_PARTY_NOTICES.md`. Then run `scripts/build-font-atlas-tool.sh`. If the joined glyphs of a font can come
out different, raise `kRasterizerVersion` (`text/include/text/AtlasFile.hpp`).
