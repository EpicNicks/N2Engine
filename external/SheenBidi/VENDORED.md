# SheenBidi, vendored

| | |
|---|---|
| Upstream | https://github.com/Tehreer/SheenBidi |
| Version | v3.1.0 (tag `v3.1.0`, released 2026-12-06) |
| Commit | `ad1e91b4fc0f70480bd817931c05699837b1b7fb` |
| Vendored on | 2027-01-01 |
| Licence | Apache 2.0 (the files `LICENSE` and `NOTICE`, unchanged) |

- `Headers/` and `Source/`: the whole upstream directories, byte for byte. Its tests, tools and build files are not here.
- `SHA256SUMS`: the SHA-256 of each file. `scripts/check-textshaping-vendor.sh` checks it, and that no other file exists.

**Local patches:** none.

**Upgrading:** replace the files from the new tag, regenerate `SHA256SUMS`, and update this file and `THIRD_PARTY_NOTICES.md`.
