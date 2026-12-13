package id.indoroleplay.android;

import com.nvidia.devtech.RuntimeDataArchivePaths;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Host tests for the production APK provider using small, deterministic ZIP fixtures. */
public final class GenerationApkAssetProviderTest {
    private int passed;
    private final List<Path> roots = new ArrayList<>();

    public static void main(String[] args) throws Exception { new GenerationApkAssetProviderTest().run(); }

    private void run() throws Exception {
        try {
            resolvesActiveGenerationAndPinnedApk();
            readsAllowlistWithFreadAndSeekSemantics();
            rejectsUnreviewedAndTraversalNames();
            rejectsBadApkPinAndMissingEntry();
            rejectsDeclaredSizeMismatch();
            rejectsDuplicateAndCrcInvalidEntries();
            boundsLiveEntryMemoryAndShutdown();
            pinsProviderToOriginalGenerationAcrossPointerChange();
            sourceApkIsNeverModified();
            System.out.println("GenerationApkAssetProviderTest: " + passed + " checks passed");
        } finally {
            for (Path root : roots) delete(root.toFile());
        }
    }

    private void resolvesActiveGenerationAndPinnedApk() throws Exception {
        Fixture f = fixture(validZip());
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            check(provider.generationId().equals("generation-fixture"), "active generation id is resolved");
            check(RuntimeDataArchivePaths.resolveActiveGeneration(f.filesDir.toFile()).id().equals(provider.generationId()),
                    "provider uses authoritative active generation resolver");
        }
        passed++;
    }

    private void readsAllowlistWithFreadAndSeekSemantics() throws Exception {
        Fixture f = fixture(validZip());
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            int handle = provider.openEntry(GenerationApkAssetProvider.MAIN_SCRIPT);
            check(handle > 0, "allowlisted entry opens");
            check(provider.sizeEntry(handle) == 3_169_739, "declared and actual size is exposed");
            check(provider.tellEntry(handle) == 0 && !provider.eofEntry(handle), "initial position and EOF");
            byte[] first = new byte[7];
            check(provider.readEntry(handle, first, 0, first.length) == 7, "bounded read returns bytes");
            check(provider.seekEntry(handle, -3, 2) == 3_169_736, "seek from end");
            byte[] tail = new byte[8];
            check(provider.readEntry(handle, tail, 0, tail.length) == 3, "partial final read");
            check(provider.eofEntry(handle), "EOF is true at entry end");
            check(provider.seekEntry(handle, -1, 0) == -1, "negative target is rejected");
            check(provider.seekEntry(handle, 1, 2) == -1, "out of range target is rejected");
            check(provider.readEntry(handle, tail, Integer.MAX_VALUE, 1) == -1, "overflowing destination range fails");
            provider.closeEntry(handle);
            provider.closeEntry(handle);
            check(provider.readEntry(handle, tail, 0, 1) == -1, "closed handle is stale and rejected");
        }
        passed++;
    }

    private void rejectsUnreviewedAndTraversalNames() throws Exception {
        Fixture f = fixture(validZip());
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            check(provider.openEntry("assets/../source/gtasa-v2.10.apk") == 0, "caller cannot select arbitrary ZIP path");
            check(provider.openEntry("assets/data/script/../../secret") == 0, "traversal request is not allowlisted");
        }
        expectInvalidArchive(zipWithEntry("assets/../secret", new byte[] {1}), "archive traversal entry rejected");
        passed++;
    }

    private void rejectsBadApkPinAndMissingEntry() throws Exception {
        Fixture f = fixture(validZip());
        var badPins = new GameDataImportTransaction.PinnedInputs(
                new GameDataImportTransaction.PinnedInput(f.pins.apk().size(), "0".repeat(64)),
                f.pins.mainObb(), f.pins.patchObb());
        expectOpenFailure(f.filesDir.toFile(), badPins, "APK hash mismatch rejects provider");
        expectInvalidArchive(zipWithout(GenerationApkAssetProvider.SCRIPT_IMAGE), "required asset must exist");
        passed++;
    }

    private void rejectsDuplicateAndCrcInvalidEntries() throws Exception {
        byte[] duplicate = zipWithDuplicates();
        replaceOnce(duplicate, "dup/name2", "dup/name1");
        expectInvalidArchive(duplicate, "duplicate central-directory name rejected");
        expectInvalidArchive(zipWithCaseAmbiguousEntries(), "case-fold ambiguous names are rejected");

        byte[] badCrc = validZip();
        corruptCentralCrc(badCrc, GenerationApkAssetProvider.MAIN_SCRIPT);
        Fixture f = fixture(badCrc);
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            check(provider.openEntry(GenerationApkAssetProvider.MAIN_SCRIPT) == 0,
                    "entry content CRC is verified when opened");
        }
        passed++;
    }

    private void rejectsDeclaredSizeMismatch() throws Exception {
        byte[] wrongSize = zip(new String[] {GenerationApkAssetProvider.ASSET_FILE,
                GenerationApkAssetProvider.MAIN_SCRIPT, GenerationApkAssetProvider.SCRIPT_IMAGE},
                new int[] {3_499, 32, 561_152});
        expectInvalidArchive(wrongSize, "declared resource size must match reviewed exact size");
        passed++;
    }

    private void boundsLiveEntryMemoryAndShutdown() throws Exception {
        Fixture f = fixture(validZip());
        GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins);
        int first = provider.openEntry(GenerationApkAssetProvider.MAIN_SCRIPT);
        int second = provider.openEntry(GenerationApkAssetProvider.SCRIPT_IMAGE);
        int third = provider.openEntry(GenerationApkAssetProvider.ASSET_FILE);
        check(first > 0 && second > 0 && third > 0, "reviewed entries fit the 4 MiB aggregate cap");
        int excess = provider.openEntry(GenerationApkAssetProvider.MAIN_SCRIPT);
        check(excess == 0, "aggregate live-byte cap rejects additional entry copies");
        provider.close();
        byte[] byteRead = new byte[1];
        check(provider.readEntry(first, byteRead, 0, 1) == -1, "shutdown invalidates outstanding handles");
        passed++;
    }

    private void pinsProviderToOriginalGenerationAcrossPointerChange() throws Exception {
        Fixture f = fixture(validZip());
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            Files.writeString(f.gameData.resolve("active-generation"), "generation-replaced\n");
            check(provider.openEntry(GenerationApkAssetProvider.ASSET_FILE) > 0,
                    "existing provider remains pinned to its original generation snapshot");
            check(provider.generationId().equals("generation-fixture"), "generation identity cannot silently switch");
        }
        passed++;
    }

    private void sourceApkIsNeverModified() throws Exception {
        byte[] zip = validZip();
        Fixture f = fixture(zip);
        String before = sha(zip);
        byte[] mainBefore = Files.readAllBytes(f.gameData.resolve(
                "generations/generation-fixture/data/oob/com.rockstargames.gtasa/" + GameDataImportTransaction.MAIN_OBB));
        byte[] patchBefore = Files.readAllBytes(f.gameData.resolve(
                "generations/generation-fixture/data/oob/com.rockstargames.gtasa/" + GameDataImportTransaction.PATCH_OBB));
        try (GenerationApkAssetProvider provider = GenerationApkAssetProvider.openActive(f.filesDir.toFile(), f.pins)) {
            int id = provider.openEntry(GenerationApkAssetProvider.SCRIPT_IMAGE);
            byte[] out = new byte[64];
            provider.readEntry(id, out, 0, out.length);
            provider.closeEntry(id);
        }
        check(before.equals(sha(Files.readAllBytes(f.apk))), "provider leaves source APK bytes unchanged");
        check(java.util.Arrays.equals(mainBefore, Files.readAllBytes(f.gameData.resolve(
                "generations/generation-fixture/data/oob/com.rockstargames.gtasa/" + GameDataImportTransaction.MAIN_OBB))),
                "provider does not mutate immutable main OBB generation data");
        check(java.util.Arrays.equals(patchBefore, Files.readAllBytes(f.gameData.resolve(
                "generations/generation-fixture/data/oob/com.rockstargames.gtasa/" + GameDataImportTransaction.PATCH_OBB))),
                "provider does not mutate immutable patch OBB generation data");
        passed++;
    }

    private void expectInvalidArchive(byte[] archive, String message) throws Exception {
        Fixture f = fixture(archive);
        expectOpenFailure(f.filesDir.toFile(), f.pins, message);
    }

    private void expectOpenFailure(File root, GameDataImportTransaction.PinnedInputs pins, String message) throws Exception {
        boolean failed = false;
        try (GenerationApkAssetProvider ignored = GenerationApkAssetProvider.openActive(root, pins)) { }
        catch (Exception expected) { failed = true; }
        check(failed, message);
    }

    private Fixture fixture(byte[] apkBytes) throws Exception {
        Path filesDir = Files.createTempDirectory("generation-apk-provider-");
        roots.add(filesDir);
        Path gameData = filesDir.resolve("game-data");
        Path gen = gameData.resolve("generations/generation-fixture");
        Path apk = gen.resolve("source/gtasa-v2.10.apk");
        Files.createDirectories(apk.getParent());
        Files.write(apk, apkBytes);
        byte[] main = {1, 2, 3}; byte[] patch = {4, 5};
        Path obb = gen.resolve("data/oob/com.rockstargames.gtasa");
        Files.createDirectories(obb);
        Files.write(obb.resolve(GameDataImportTransaction.MAIN_OBB), main);
        Files.write(obb.resolve(GameDataImportTransaction.PATCH_OBB), patch);
        GameDataImportTransaction.PinnedInputs pins = new GameDataImportTransaction.PinnedInputs(
                new GameDataImportTransaction.PinnedInput(apkBytes.length, sha(apkBytes)),
                new GameDataImportTransaction.PinnedInput(main.length, sha(main)),
                new GameDataImportTransaction.PinnedInput(patch.length, sha(patch)));
        String marker = "format=1\npackage=" + GameDataImportTransaction.PACKAGE + "\nversion=2.10\n"
                + "apk.bytes=" + pins.apk().size() + "\napk.sha256=" + pins.apk().sha256() + "\n"
                + "main.bytes=" + pins.mainObb().size() + "\nmain.sha256=" + pins.mainObb().sha256()
                + "\nmain.entries=1\npatch.bytes=" + pins.patchObb().size() + "\npatch.sha256="
                + pins.patchObb().sha256() + "\npatch.entries=1\n";
        Files.writeString(gen.resolve("READY"), marker);
        Files.writeString(gameData.resolve("active-generation"), "generation-fixture\n");
        return new Fixture(filesDir, gameData, apk, pins);
    }

    private byte[] validZip() throws Exception {
        return zip(new String[] {GenerationApkAssetProvider.ASSET_FILE, GenerationApkAssetProvider.MAIN_SCRIPT,
                GenerationApkAssetProvider.SCRIPT_IMAGE}, new int[] {3_499, 3_169_739, 561_152});
    }

    private byte[] zipWithout(String omitted) throws Exception {
        List<String> names = new ArrayList<>(); List<Integer> sizes = new ArrayList<>();
        for (var e : List.of(GenerationApkAssetProvider.ASSET_FILE, GenerationApkAssetProvider.MAIN_SCRIPT,
                GenerationApkAssetProvider.SCRIPT_IMAGE)) if (!e.equals(omitted)) {
            names.add(e); sizes.add(e.equals(GenerationApkAssetProvider.ASSET_FILE) ? 3_499
                    : e.equals(GenerationApkAssetProvider.MAIN_SCRIPT) ? 3_169_739 : 561_152);
        }
        return zip(names.toArray(new String[0]), sizes.stream().mapToInt(Integer::intValue).toArray());
    }

    private byte[] zipWithEntry(String name, byte[] contents) throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(output)) {
            for (var e : List.of(GenerationApkAssetProvider.ASSET_FILE, GenerationApkAssetProvider.MAIN_SCRIPT,
                    GenerationApkAssetProvider.SCRIPT_IMAGE)) {
                int size = e.equals(GenerationApkAssetProvider.ASSET_FILE) ? 3_499
                        : e.equals(GenerationApkAssetProvider.MAIN_SCRIPT) ? 3_169_739 : 561_152;
                entry(zip, e, new byte[size]);
            }
            entry(zip, name, contents);
        }
        return output.toByteArray();
    }

    private byte[] zipWithDuplicates() throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(output)) {
            entry(zip, GenerationApkAssetProvider.ASSET_FILE, new byte[3_499]);
            entry(zip, GenerationApkAssetProvider.MAIN_SCRIPT, new byte[3_169_739]);
            entry(zip, GenerationApkAssetProvider.SCRIPT_IMAGE, new byte[561_152]);
            entry(zip, "dup/name1", new byte[] {1});
            entry(zip, "dup/name2", new byte[] {2});
        }
        return output.toByteArray();
    }

    private byte[] zipWithCaseAmbiguousEntries() throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(output)) {
            entry(zip, GenerationApkAssetProvider.ASSET_FILE, new byte[3_499]);
            entry(zip, GenerationApkAssetProvider.MAIN_SCRIPT, new byte[3_169_739]);
            entry(zip, GenerationApkAssetProvider.SCRIPT_IMAGE, new byte[561_152]);
            entry(zip, "dup/Name", new byte[] {1});
            entry(zip, "dup/name", new byte[] {2});
        }
        return output.toByteArray();
    }

    private byte[] zip(String[] names, int[] sizes) throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(output)) {
            for (int i = 0; i < names.length; i++) entry(zip, names[i], new byte[sizes[i]]);
        }
        return output.toByteArray();
    }

    private void entry(ZipOutputStream zip, String name, byte[] data) throws Exception {
        zip.putNextEntry(new ZipEntry(name)); zip.write(data); zip.closeEntry();
    }

    private void replaceOnce(byte[] data, String from, String to) {
        byte[] needle = from.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        byte[] replacement = to.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        check(needle.length == replacement.length, "duplicate fixture names are equal length");
        int index = lastIndexOf(data, needle);
        if (index < 0) throw new AssertionError("fixture name not found");
        System.arraycopy(replacement, 0, data, index, replacement.length);
    }

    private void corruptCentralCrc(byte[] data, String name) {
        byte[] needle = name.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        for (int i = data.length - needle.length - 16; i >= 0; i--) {
            if (data[i] == 'P' && data[i + 1] == 'K' && data[i + 2] == 1 && data[i + 3] == 2
                    && matches(data, i + 46, needle)) {
                int crc = i + 16;
                data[crc] ^= 0x7f;
                return;
            }
        }
        throw new AssertionError("central directory entry not found");
    }

    private int lastIndexOf(byte[] data, byte[] needle) {
        for (int i = data.length - needle.length; i >= 0; i--) if (matches(data, i, needle)) return i;
        return -1;
    }
    private boolean matches(byte[] data, int at, byte[] needle) {
        if (at < 0 || at + needle.length > data.length) return false;
        for (int i = 0; i < needle.length; i++) if (data[at + i] != needle[i]) return false;
        return true;
    }

    private String sha(byte[] bytes) throws Exception {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }
    private String sha(Path path) throws Exception { return sha(Files.readAllBytes(path)); }
    private void check(boolean condition, String message) { if (!condition) throw new AssertionError(message); passed++; }
    private void delete(File file) { File[] children = file.listFiles(); if (children != null) for (File child : children) delete(child); file.delete(); }
    private record Fixture(Path filesDir, Path gameData, Path apk, GameDataImportTransaction.PinnedInputs pins) { }
}
