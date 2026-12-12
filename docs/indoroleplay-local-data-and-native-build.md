# IndoRoleplay local data intake and native build notes

This document records the app-private data contract and the local-only ARM64 build path for the
`indoroleplay` integration. A successful import does not authorize or enable native runtime loading.

## SAF input contract

The Android document-tree importer expects these exact names under one user-selected tree:

```text
gtasa-v2.10.apk
data/oob/com.rockstargames.gtasa/main.8.com.rockstargames.gtasa.obb
data/oob/com.rockstargames.gtasa/patch.8.com.rockstargames.gtasa.obb
```

The source docs in this repository identify package `com.rockstargames.gtasa`, version `2.10`, and
the two OBB names. They do not provide trusted publisher hashes. The importer copies with a bounded
64 KiB buffer to `filesDir/game-data/generations/.staging-*`, records local SHA-256 values, checks APK
package/version metadata without installing the APK, and streams every ZIP member to validate archive
readability. These hashes are import records only; they do not prove publisher identity, legality,
authenticity, or compatibility. No publisher key or expected hash is configured.

After validation, the importer writes and syncs a `READY` marker, atomically renames the generation into
`filesDir/game-data/generations/generation-*`, and atomically replaces `filesDir/game-data/active-generation`.
The previous generation remains untouched if import or pointer publication fails. Startup removes
incomplete `.staging-*` trees and a pending pointer. It removes unreferenced complete generations only
after the active generation itself validates; if the pointer is invalid it preserves complete
generations for recovery. The APK and OBBs remain private to the app and are never uploaded, packaged
in the IndoRoleplay APK, or added to Git/CI.

The Android UI reports the last import operation separately from `GameDataManager.isReady()`, the
single readiness query for the active generation. A failed replacement or low-storage error stays
visible while a previously validated generation can still be reported READY. Native runtime
availability is separate and remains false in the current app.

`WarMedia.FileGetArchiveName()` maps engine `OSFA_DataMain` (1) and `OSFA_DataPatch` (2) to the
validated files under the active generation. `OSFA_Application` (0) is rejected. Both OBBs, the APK
record, package/version and size/hash metadata must be present in a bounded, well-formed marker.
The engine's `CFileMgr::Initialise()` passes both names to `ZIP_FileCreate`, mounts only successful
ZIP handles, and frees the returned path strings. An absent or invalid generation therefore returns
an empty name and cannot be presented as READY by the importer.

## Local native build source and constraints

The owner branch at `512f8248c699865e87ca75b72efa8484f991b617` contains reconstructed `src/`, the ARM64
build configuration, `tools/`, and required third-party source. The sparse checkout was expanded only
to `orig/arm64`, `thirdparty/`, `nix/`, and `.envrc` (about 82 MiB added; checkout now about 171 MiB).
The matching target is `make ARCH=arm64`, output `build/arm64/libGTASA.so`, using `orig/arm64/pieces.tar.zst`
plus source and third-party directories. These original-derived pieces contain link/debug/symbol
material, not game assets. README states the generated library is byte-identical to the original
proprietary `libGTASA.so`; it is a matching/reconstructed binary, not an independently implemented
engine. Do not publish it, package it into CI, or distribute it without explicit rights clearance.

The repository's documented reproducible shell is `nix-shell nix/ci-shell.nix --run 'make ARCH=arm64'`.
It pins a nixpkgs tarball and obtains Android NDK r15c components from Google's archive. It also needs
the Linux x86_64 NDK toolchain, Wine, zstd, binutils, make, Python with pyelftools/capstone, and Unix
sockets for Wine. It targets Linux x86_64; this Apple M1 macOS host has neither `nix` nor `devenv`.
The installed Android NDK 26.3.11579264 and CMake 3.22.1 are not the matching compiler: repository
evidence identifies NDK r15c / Android clang 5.0.300080, GCC 4.9 binutils and Windows-hosted clang under
Wine as necessary for a byte-identical build. The native matching build was not run in this phase.

The repo's `orig/arm64/libSCAnd.so.txt` and `orig/arm64/libOpenAL64.so.txt` are symbol/link stubs, not
runtime libraries. The actual Android runtime dependency inventory names `libSCAnd.so` and
`libOpenAL64.so` for arm64. Their actual user-owned copies, ELF dependency closure and redistribution
permissions have not been supplied or validated here. A matching `libGTASA.so` is therefore not enough
to enable runtime loading. No native library, proprietary dependency, APK, OBB, signing material or game
asset is part of this change.

## Verification performed and current blockers

The dependency-free synthetic host tests can be run from the engine root with the existing JDK 17:

```sh
JDK=/opt/homebrew/Cellar/openjdk@17/17.0.21.1/libexec/openjdk.jdk/Contents/Home
OUT=$(mktemp -d /tmp/irp-obb-test.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
"$JDK/bin/javac" --release 17 -d "$OUT" \
  android-integration/java/com/nvidia/devtech/RuntimeDataArchivePaths.java \
  android-integration/java/id/indoroleplay/android/GameDataImportTransaction.java \
  android-integration/test/com/nvidia/devtech/RuntimeDataArchivePathsTest.java \
  android-integration/test/id/indoroleplay/android/GameDataImportTransactionTest.java
"$JDK/bin/java" -ea -cp "$OUT" com.nvidia.devtech.RuntimeDataArchivePathsTest
"$JDK/bin/java" -ea -cp "$OUT" id.indoroleplay.android.GameDataImportTransactionTest
```

The tests use synthetic APK bytes and ZIP archives with a synthetic APK metadata inspector; they do
not represent genuine GTA data. The transaction suite covers cancellation before and during APK/OBB
copies, interrupted replacement, insufficient space with or without an active generation, wrong package/version, missing main/patch OBB,
corrupt archives, incomplete markers, atomic pointer replacement, failed replacement preservation,
restart cleanup/recovery, repeated recovery, and duplicate import admission. The path suite checks
DataMain/DataPatch mapping, invalid pointers/markers, missing companion archives, repeated resolution,
and generation switching. `GameDataManagerSafInstrumentationTest` is wired to the app test source set
and compiles against the installed SDK's optional test runner. It checks that the app's import button
launches the tree picker, cancellation does not begin an import, runtime remains disabled, and a newly
constructed manager reads the same durable readiness. It has not run on a device/emulator and does not
validate real DocumentsProvider permissions or streams.

The Android-facing importer also compiles against the installed API 37 `android.jar`; that is a
source-compile check, not SAF/device validation. No Android device or emulator is available.

After expanding the sparse checkout to include the already tracked `android-integration/java` tree,
the offline `:app:assembleDebug` and instrumentation Java compilation succeeded with Gradle 9.7.0,
JDK 17, and the installed SDK Platform 37. The artifact is `app/build/outputs/apk/debug/app-debug.apk`
(1,010,920 bytes; SHA-256
`06492d6a997f7522f5e1be170bc5a908ca7e55586171605dfb136836dae67675`), package
`id.indoroleplay.android`, versionCode 1, versionName `0.1.0-synthetic`, minSdk 26, targetSdk 37.
Its IndoRoleplay debug signature verifies. The APK contains no native libraries, OBBs, or GTA data;
native loading and PLAY remain disabled. No device/emulator launch was possible.

The native engine build was not run: this Apple M1 macOS host has neither `nix` nor `devenv`, while
the documented pinned build shell and compiler are Linux x86_64 + Wine based. The installed NDK
26.3.11579264 and CMake 3.22.1 cannot reproduce the matching output. A native build additionally
needs the documented local build environment and rights-cleared runtime dependencies. A gameplay
frame further requires user-supplied compatible game data and real-device/emulator validation.
