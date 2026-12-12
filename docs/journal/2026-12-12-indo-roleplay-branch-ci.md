# IndoRoleplay branch baseline checks

The owner-authorized `indoroleplay` branch starts from the same commit as the
fork's `main` and upstream `main` (`3522df1564fa94741cebb7b71bcb704e87d20e52`).
The existing CI workflow previously ran on pushes to `main` only. Add
`indoroleplay` to that push filter so the branch receives the same ARMv7 and
ARM64 source rebuild, SHA-256 matching checks, and formatting check.

The workflow does not upload generated `libGTASA.so` files. The repository's
matching build requires the documented Windows NDK r15c compiler under
Wine/Linux; this macOS environment has NDK 26.3 and no Wine or Nix, so the
matching build was not run locally. IndoRoleplay-specific engine integration
must remain outside the original matching target unless a separately
verifiable build mode is added.

No engine source, game data, binary, or third-party dependency was changed.
