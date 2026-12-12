package id.indoroleplay.android;

import com.nvidia.devtech.RuntimeDataArchivePaths;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Deterministic host tests using only synthetic APK metadata and ZIP fixtures. */
public final class GameDataImportTransactionTest {
    private static final long TIMEOUT_SECONDS = 5;
    private int passed;
    private final List<Fixture> fixtures = new ArrayList<>();

    public static void main(String[] args) throws Exception { new GameDataImportTransactionTest().run(); }

    private void run() throws Exception {
        try {
            cancellationBeforeCopyDoesNotPublish();
            cancellationDuringApkCopyDoesNotPublish();
            cancellationDuringObbCopyDoesNotPublish();
            interruptedCopyPreservesPreviousGeneration();
            insufficientStorageDoesNotPublish();
            insufficientStoragePreservesPreviousGeneration();
            invalidPackageIdentityDoesNotPublish();
            unsupportedVersionDoesNotPublish();
            missingMainObbDoesNotPublish();
            missingPatchObbDoesNotPublish();
            corruptArchiveDoesNotPublish();
            incompleteMarkerIsNotReady();
            validImportAndAtomicReplacement();
            failedReplacementPreservesPreviousGeneration();
            restartRecoveryRemovesPartialWorkAndKeepsActive();
            repeatedRecoveryIsIdempotent();
            duplicateImportGateRejectsConcurrentWork();
            System.out.println("GameDataImportTransactionTest: " + passed + " scenarios passed");
        } finally {
            for (Fixture fixture : fixtures) fixture.delete();
        }
    }

    private void cancellationBeforeCopyDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        AtomicBoolean cancelled = new AtomicBoolean(true);
        var result = f.run(f.validSource(), f.validIdentity(), Long.MAX_VALUE, cancelled, null);
        check(result.state() == GameDataImportTransaction.State.CANCELLED, "pre-copy cancellation state");
        check(!f.ready(), "pre-copy cancellation published no generation");
        passed++;
    }

    private void cancellationDuringApkCopyDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        AtomicBoolean cancelled = new AtomicBoolean();
        MemorySource source = f.validSource();
        source.put(GameDataImportTransaction.APK, new byte[160_000]);
        var result = f.run(source, f.validIdentity(), Long.MAX_VALUE, cancelled,
                (state, percent, item, transferred, total) -> {
                    if (item.equals(GameDataImportTransaction.APK) && transferred > 0) cancelled.set(true);
                });
        check(result.state() == GameDataImportTransaction.State.CANCELLED, "APK-copy cancellation state");
        check(!f.ready(), "partial APK copy was not published");
        check(f.stagingCount() == 0, "partial staging directory was cleaned");
        passed++;
    }

    private void cancellationDuringObbCopyDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        AtomicBoolean cancelled = new AtomicBoolean();
        var result = f.run(f.validSource(), f.validIdentity(), Long.MAX_VALUE, cancelled,
                (state, percent, item, transferred, total) -> {
                    if (item.equals(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.MAIN_OBB)
                            && transferred > 0) cancelled.set(true);
                });
        check(result.state() == GameDataImportTransaction.State.CANCELLED, "OBB-copy cancellation state");
        check(!f.ready(), "partial OBB copy was not published");
        check(f.stagingCount() == 0, "OBB staging directory was cleaned");
        passed++;
    }

    private void interruptedCopyPreservesPreviousGeneration() throws Exception {
        Fixture f = new Fixture();
        f.importValid();
        String old = f.activeId();
        MemorySource source = f.validSource();
        CountDownLatch readEntered = new CountDownLatch(1);
        CountDownLatch interruptedRead = new CountDownLatch(1);
        source.streams.put(GameDataImportTransaction.APK, new InputStream() {
            @Override public int read() throws IOException { throw new AssertionError("bulk read expected"); }
            @Override public int read(byte[] buffer, int offset, int length) throws IOException {
                readEntered.countDown();
                try { interruptedRead.await(TIMEOUT_SECONDS, TimeUnit.SECONDS); }
                catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    throw new InterruptedIOException("synthetic interrupted provider read");
                }
                throw new IOException("test gate was not interrupted");
            }
        });
        AtomicReference<GameDataImportTransaction.Result> result = new AtomicReference<>();
        Thread worker = new Thread(() -> result.set(f.run(source, f.validIdentity(), Long.MAX_VALUE,
                new AtomicBoolean(), null)), "synthetic-interrupted-import");
        worker.start();
        await(readEntered, "copy did not reach provider read");
        worker.interrupt();
        worker.join(TimeUnit.SECONDS.toMillis(TIMEOUT_SECONDS));
        check(!worker.isAlive(), "interrupted import worker terminated");
        check(result.get().state() == GameDataImportTransaction.State.CANCELLED,
                "interrupted replacement reports CANCELLED");
        check(f.activeId().equals(old), "interrupted copy did not replace active pointer");
        check(f.ready(), "previous validated generation is still ready");
        check(f.stagingCount() == 0, "interrupted staging directory was cleaned");
        passed++;
    }

    private void insufficientStorageDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        var result = f.run(f.validSource(), f.validIdentity(), 1, new AtomicBoolean(), null);
        check(result.state() == GameDataImportTransaction.State.INSUFFICIENT_STORAGE, "storage failure state");
        check(!f.ready(), "storage failure did not publish");
        passed++;
    }

    private void insufficientStoragePreservesPreviousGeneration() throws Exception {
        Fixture f = new Fixture(); f.importValid();
        String active = f.activeId();
        var result = f.run(f.validSource(), f.validIdentity(), 1, new AtomicBoolean(), null);
        check(result.state() == GameDataImportTransaction.State.INSUFFICIENT_STORAGE,
                "replacement reports insufficient storage");
        check(f.activeId().equals(active) && f.ready(), "low-space replacement preserves active generation");
        check(result.message().contains("previous validated generation remains active"),
                "replacement error explains preserved data");
        passed++;
    }

    private void invalidPackageIdentityDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        var result = f.run(f.validSource(), new GameDataImportTransaction.ApkIdentity("synthetic.wrong", "2.10"),
                Long.MAX_VALUE, new AtomicBoolean(), null);
        check(result.state() == GameDataImportTransaction.State.INVALID, "wrong package rejected");
        check(!f.ready(), "wrong package did not publish");
        passed++;
    }

    private void unsupportedVersionDoesNotPublish() throws Exception {
        Fixture f = new Fixture();
        var result = f.run(f.validSource(), new GameDataImportTransaction.ApkIdentity(
                GameDataImportTransaction.PACKAGE, "9.9-synthetic"), Long.MAX_VALUE, new AtomicBoolean(), null);
        check(result.state() == GameDataImportTransaction.State.INVALID, "unsupported version rejected");
        check(!f.ready(), "unsupported version did not publish");
        passed++;
    }

    private void missingMainObbDoesNotPublish() throws Exception {
        Fixture f = new Fixture(); MemorySource source = f.validSource();
        source.missing(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.MAIN_OBB);
        check(f.run(source, f.validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null).state()
                == GameDataImportTransaction.State.INCOMPLETE, "missing main OBB rejected");
        check(!f.ready(), "missing main OBB did not publish"); passed++;
    }

    private void missingPatchObbDoesNotPublish() throws Exception {
        Fixture f = new Fixture(); MemorySource source = f.validSource();
        source.missing(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.PATCH_OBB);
        check(f.run(source, f.validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null).state()
                == GameDataImportTransaction.State.INCOMPLETE, "missing patch OBB rejected");
        check(!f.ready(), "missing patch OBB did not publish"); passed++;
    }

    private void corruptArchiveDoesNotPublish() throws Exception {
        Fixture f = new Fixture(); MemorySource source = f.validSource();
        source.put(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.PATCH_OBB,
                "not-a-zip".getBytes(StandardCharsets.UTF_8));
        check(f.run(source, f.validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null).state()
                == GameDataImportTransaction.State.INVALID, "corrupt OBB rejected");
        check(!f.ready(), "corrupt OBB did not publish"); passed++;
    }

    private void incompleteMarkerIsNotReady() throws Exception {
        Fixture f = new Fixture(); f.importValid();
        Path marker = f.activeGeneration().resolve("READY");
        Files.writeString(marker, "format=1\npackage=com.rockstargames.gtasa\n", StandardCharsets.UTF_8);
        check(!f.ready(), "incomplete completion marker cannot establish readiness");
        check(RuntimeDataArchivePaths.resolve(f.filesDir, RuntimeDataArchivePaths.DATA_MAIN).isEmpty(),
                "FileMgr path rejected for incomplete marker"); passed++;
    }

    private void validImportAndAtomicReplacement() throws Exception {
        Fixture f = new Fixture();
        var first = f.run(f.validSource(), f.validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null);
        check(first.state() == GameDataImportTransaction.State.READY && f.ready(), "synthetic import becomes ready");
        String firstId = f.activeId();
        check(f.archive(RuntimeDataArchivePaths.DATA_MAIN).endsWith(GameDataImportTransaction.MAIN_OBB), "DataMain path mapping");
        check(f.archive(RuntimeDataArchivePaths.DATA_PATCH).endsWith(GameDataImportTransaction.PATCH_OBB), "DataPatch path mapping");
        MemorySource replacement = f.validSource(); replacement.put(GameDataImportTransaction.APK,
                "synthetic-apk-replacement".getBytes(StandardCharsets.UTF_8));
        var second = f.run(replacement, f.validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null);
        check(second.state() == GameDataImportTransaction.State.READY, "second generation committed");
        check(!f.activeId().equals(firstId), "pointer switched to a different generation");
        check(f.ready(), "new complete generation is ready after pointer switch");
        passed++;
    }

    private void failedReplacementPreservesPreviousGeneration() throws Exception {
        Fixture f = new Fixture(); f.importValid();
        String active = f.activeId();
        MemorySource bad = f.validSource(); bad.put(GameDataImportTransaction.APK,
                "synthetic-apk-replacement".getBytes(StandardCharsets.UTF_8));
        var result = f.run(bad, new GameDataImportTransaction.ApkIdentity("wrong.package", "2.10"),
                Long.MAX_VALUE, new AtomicBoolean(), null);
        check(result.state() == GameDataImportTransaction.State.INVALID, "failed replacement reports INVALID");
        check(f.activeId().equals(active), "failed replacement did not change active pointer");
        check(f.ready(), "old generation still validates after replacement failure");
        check(f.stagingCount() == 0, "failed replacement temporary files cleaned"); passed++;
    }

    private void restartRecoveryRemovesPartialWorkAndKeepsActive() throws Exception {
        Fixture f = new Fixture(); f.importValid();
        String active = f.activeId();
        Path generations = f.root().resolve("generations");
        Path staging = generations.resolve(".staging-process-death");
        Files.createDirectories(staging); Files.writeString(staging.resolve("partial"), "x");
        Path orphan = generations.resolve("generation-orphan"); Files.createDirectories(orphan);
        Files.writeString(orphan.resolve("READY"), "orphan");
        Files.writeString(f.root().resolve("active-generation.pending"), "generation-orphan\n");
        GameDataImportTransaction.recover(f.filesDir);
        check(f.activeId().equals(active), "recovery keeps active pointer");
        check(f.ready(), "recovery preserves active validated generation");
        check(!Files.exists(staging), "recovery removes interrupted staging tree");
        check(!Files.exists(orphan), "recovery removes unreferenced generation only after active validation");
        check(!Files.exists(f.root().resolve("active-generation.pending")), "recovery clears pending pointer file");
        passed++;
    }

    private void repeatedRecoveryIsIdempotent() throws Exception {
        Fixture f = new Fixture(); f.importValid();
        GameDataImportTransaction.recover(f.filesDir);
        GameDataImportTransaction.recover(f.filesDir);
        check(f.ready(), "repeated recovery leaves active generation ready"); passed++;
    }

    private void duplicateImportGateRejectsConcurrentWork() {
        var gate = new GameDataImportTransaction.ImportGate();
        check(gate.tryEnter(), "first import admitted");
        check(!gate.tryEnter(), "concurrent duplicate import rejected");
        gate.leave(); check(gate.tryEnter(), "new import admitted after prior completion");
        gate.leave(); passed++;
    }

    private static void await(CountDownLatch latch, String message) throws InterruptedException {
        if (!latch.await(TIMEOUT_SECONDS, TimeUnit.SECONDS)) throw new AssertionError(message);
    }

    private void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    private final class Fixture {
        final Path sandbox;
        final File filesDir;
        Fixture() throws IOException {
            sandbox = Files.createTempDirectory("irp-import-test-"); filesDir = sandbox.toFile(); fixtures.add(this);
        }
        Path root() { return filesDir.toPath().resolve("game-data"); }
        Path activeGeneration() throws IOException {
            String id = Files.readString(root().resolve("active-generation")).trim();
            return root().resolve("generations").resolve(id);
        }
        String activeId() throws IOException { return Files.readString(root().resolve("active-generation")).trim(); }
        String archive(int type) { return RuntimeDataArchivePaths.resolve(filesDir, type); }
        boolean ready() { return GameDataImportTransaction.isReady(filesDir); }
        long stagingCount() throws IOException {
            Path generations = root().resolve("generations");
            if (!Files.isDirectory(generations)) return 0;
            try (var list = Files.list(generations)) { return list.filter(p -> p.getFileName().toString().startsWith(".staging-")).count(); }
        }
        void delete() throws IOException {
            if (!Files.exists(sandbox)) return;
            try (var entries = Files.walk(sandbox)) {
                entries.sorted((left, right) -> right.compareTo(left)).forEach(path -> path.toFile().delete());
            }
        }
        MemorySource validSource() {
            MemorySource source = new MemorySource();
            source.put(GameDataImportTransaction.APK, "synthetic-apk".getBytes(StandardCharsets.UTF_8));
            source.put(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.MAIN_OBB, zip("main"));
            source.put(GameDataImportTransaction.OBB_DIRECTORY + "/" + GameDataImportTransaction.PATCH_OBB, zip("patch"));
            return source;
        }
        GameDataImportTransaction.ApkIdentity validIdentity() {
            return new GameDataImportTransaction.ApkIdentity(GameDataImportTransaction.PACKAGE, GameDataImportTransaction.VERSION);
        }
        GameDataImportTransaction.Result run(MemorySource source, GameDataImportTransaction.ApkIdentity identity,
                long available, AtomicBoolean cancelled, GameDataImportTransaction.Listener listener) {
            return new GameDataImportTransaction().run(filesDir, source, apk -> identity, () -> available,
                    cancelled::get, new Object(), listener);
        }
        void importValid() throws IOException {
            var result = run(validSource(), validIdentity(), Long.MAX_VALUE, new AtomicBoolean(), null);
            if (result.state() != GameDataImportTransaction.State.READY) throw new AssertionError(result.message());
        }
    }

    private static final class MemorySource implements GameDataImportTransaction.Source {
        final Map<String, byte[]> data = new HashMap<>();
        final Map<String, InputStream> streams = new HashMap<>();
        final java.util.Set<String> missing = new java.util.HashSet<>();
        void put(String path, byte[] bytes) { data.put(path, bytes); missing.remove(path); }
        void missing(String path) { data.remove(path); missing.add(path); }
        @Override public GameDataImportTransaction.SourceFile find(String path) {
            if (missing.contains(path) || !data.containsKey(path)) return null;
            return new GameDataImportTransaction.SourceFile(path, data.get(path).length, path);
        }
        @Override public InputStream open(GameDataImportTransaction.SourceFile file) {
            InputStream override = streams.remove(file.relativePath());
            return override == null ? new ByteArrayInputStream(data.get(file.relativePath())) : override;
        }
    }

    private static byte[] zip(String name) {
        try {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
                zip.putNextEntry(new ZipEntry(name + ".synthetic")); zip.write(name.getBytes(StandardCharsets.UTF_8)); zip.closeEntry();
            }
            return bytes.toByteArray();
        } catch (IOException failure) { throw new AssertionError(failure); }
    }
}
