package id.indoroleplay.android;

import com.nvidia.devtech.RuntimeDataArchivePaths;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.Enumeration;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.CancellationException;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import java.util.function.LongSupplier;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Platform-neutral, transactional file pipeline used by the Android SAF adapter. */
public final class GameDataImportTransaction {
    public static final String APK = "gtasa-v2.10.apk";
    public static final String PACKAGE = "com.rockstargames.gtasa";
    public static final String VERSION = "2.10";
    public static final String MAIN_OBB = "main.8.com.rockstargames.gtasa.obb";
    public static final String PATCH_OBB = "patch.8.com.rockstargames.gtasa.obb";
    public static final String OBB_DIRECTORY = "data/oob/com.rockstargames.gtasa";
    private static final String ACTIVE = "active-generation";
    private static final int BUFFER_SIZE = 64 * 1024;

    public enum State { IMPORTING, VALIDATING, READY, INVALID, INCOMPLETE, INSUFFICIENT_STORAGE, CANCELLED }
    public interface Source {
        SourceFile find(String relativePath) throws IOException;
        InputStream open(SourceFile file) throws IOException;
    }
    public interface ApkInspector { ApkIdentity inspect(File apk) throws Exception; }
    public interface Listener { void onProgress(State state, int percent, String item, long transferred, long total); }
    public record SourceFile(String relativePath, long size, Object token) { }
    public record ApkIdentity(String packageName, String versionName) { }
    public record Result(State state, String message, String generation) { }

    private record Copied(long bytes, String sha256) { }
    private record Item(String path, String markerKey, String outputPath, boolean archive) { }
    private static final Item APK_ITEM = new Item(APK, "apk", "source/" + APK, false);
    private static final Item MAIN_ITEM = new Item(OBB_DIRECTORY + "/" + MAIN_OBB, "main",
            OBB_DIRECTORY + "/" + MAIN_OBB, true);
    private static final Item PATCH_ITEM = new Item(OBB_DIRECTORY + "/" + PATCH_OBB, "patch",
            OBB_DIRECTORY + "/" + PATCH_OBB, true);
    private static final Item[] ITEMS = {APK_ITEM, MAIN_ITEM, PATCH_ITEM};

    /** A small single-import gate that is also usable in host tests. */
    public static final class ImportGate {
        private final AtomicBoolean active = new AtomicBoolean();
        public boolean tryEnter() { return active.compareAndSet(false, true); }
        public void leave() { active.set(false); }
        public boolean isActive() { return active.get(); }
    }

    public Result run(File filesDir, Source source, ApkInspector apkInspector, LongSupplier availableBytes,
                      BooleanSupplier cancelled, Object commitLock, Listener listener) {
        File root = new File(filesDir, "game-data");
        boolean previousReady = isReady(filesDir);
        File stage = null;
        File published = null;
        boolean committed = false;
        long total = 0;
        try {
            checkCancelled(cancelled);
            SourceFile[] sources = new SourceFile[ITEMS.length];
            for (int i = 0; i < ITEMS.length; i++) {
                checkCancelled(cancelled);
                Item item = ITEMS[i];
                sources[i] = source.find(item.path);
                if (sources[i] == null)
                    throw new Failure(State.INCOMPLETE, "Missing required item: " + item.path);
                if (!item.path.equals(sources[i].relativePath()) || sources[i].size() <= 0)
                    throw new Failure(State.INVALID, "Invalid or empty source item: " + item.path);
                total = Math.addExact(total, sources[i].size());
            }
            checkCancelled(cancelled);
            long available = availableBytes.getAsLong();
            if (available < 0 || total > available)
                throw new Failure(State.INSUFFICIENT_STORAGE,
                        "Need " + total + " bytes; app-private storage has " + available + " bytes available");

            File generations = new File(root, "generations");
            if (!generations.isDirectory() && !generations.mkdirs())
                throw new Failure(State.INVALID, "Generation storage cannot be created");
            String generation = "generation-" + UUID.randomUUID();
            stage = new File(generations, ".staging-" + generation.substring("generation-".length()));
            if (!stage.mkdir()) throw new Failure(State.INVALID, "Import staging directory cannot be created");

            Copied[] copies = new Copied[ITEMS.length];
            long transferred = 0;
            notify(listener, State.IMPORTING, 0, "Preparing import", transferred, total);
            for (int i = 0; i < ITEMS.length; i++) {
                Item item = ITEMS[i];
                File output = new File(stage, item.outputPath);
                File parent = output.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs())
                    throw new Failure(State.INVALID, "Import directory cannot be created");
                copies[i] = copy(source, sources[i], output, transferred, total, cancelled, listener);
                transferred = Math.addExact(transferred, copies[i].bytes);
            }
            checkCancelled(cancelled);
            notify(listener, State.VALIDATING, 99, "Validating APK identity and OBB archives", transferred, total);

            ApkIdentity identity;
            try { identity = apkInspector.inspect(new File(stage, APK_ITEM.outputPath)); }
            catch (Exception invalid) { throw new Failure(State.INVALID, "APK package metadata could not be read"); }
            if (identity == null || !PACKAGE.equals(identity.packageName()))
                throw new Failure(State.INVALID, "APK package must be " + PACKAGE);
            if (!VERSION.equals(identity.versionName()))
                throw new Failure(State.INVALID, "APK versionName must be " + VERSION);

            int[] entryCounts = new int[ITEMS.length];
            entryCounts[0] = 0;
            entryCounts[1] = validateArchive(new File(stage, MAIN_ITEM.outputPath), cancelled);
            entryCounts[2] = validateArchive(new File(stage, PATCH_ITEM.outputPath), cancelled);
            checkCancelled(cancelled);

            String marker = marker(copies, entryCounts);
            File pendingMarker = new File(stage, "READY.pending");
            writeSynced(pendingMarker, marker);
            Files.move(pendingMarker.toPath(), new File(stage, "READY").toPath(), StandardCopyOption.ATOMIC_MOVE);

            published = new File(generations, generation);
            Files.move(stage.toPath(), published.toPath(), StandardCopyOption.ATOMIC_MOVE);
            stage = null;
            synchronized (commitLock) {
                checkCancelled(cancelled);
                publishPointer(root, generation);
                committed = true;
            }
            notify(listener, State.READY, 100, "Validated data is ready", total, total);
            return new Result(State.READY,
                    "APK package/version and both OBB archives validated; no publisher hash was available", generation);
        } catch (Failure failure) {
            return failed(filesDir, previousReady, failure.state, failure.getMessage());
        } catch (InterruptedIOException | CancellationException interrupted) {
            return failed(filesDir, previousReady, State.CANCELLED, "Import cancelled or interrupted; active data is unchanged");
        } catch (ArithmeticException overflow) {
            return failed(filesDir, previousReady, State.INVALID, "Selected runtime-data sizes exceed supported limits");
        } catch (SecurityException revoked) {
            return failed(filesDir, previousReady, State.INCOMPLETE, "Folder access was revoked; select the runtime folder again");
        } catch (Exception failure) {
            return failed(filesDir, previousReady, State.INVALID,
                    "Runtime data import failed (" + failure.getClass().getSimpleName() + ")");
        } finally {
            if (stage != null) deleteManagedTree(stage);
            if (!committed && published != null) deleteManagedTree(published);
        }
    }

    public static boolean isReady(File filesDir) {
        return !RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_MAIN).isEmpty()
                && !RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_PATCH).isEmpty();
    }

    /** Delete interrupted staging and safe-to-discard orphan generations; retain data if pointer is invalid. */
    public static void recover(File filesDir) {
        File root = new File(filesDir, "game-data");
        File generations = new File(root, "generations");
        File[] children = generations.listFiles();
        if (children != null) {
            for (File child : children) {
                if (child.isDirectory() && child.getName().startsWith(".staging-")) deleteManagedTree(child);
            }
        }
        new File(root, ACTIVE + ".pending").delete();
        String active = activeGeneration(root);
        if (active.isEmpty() || !isReady(filesDir)) return;
        children = generations.listFiles();
        if (children != null) for (File child : children) {
            if (child.isDirectory() && child.getName().startsWith("generation-")
                    && !child.getName().equals(active)) deleteManagedTree(child);
        }
    }

    private static Result failed(File filesDir, boolean previousReady, State failure, String message) {
        if (previousReady && isReady(filesDir))
            return new Result(failure, message + "; previous validated generation remains active",
                    activeGeneration(new File(filesDir, "game-data")));
        return new Result(failure, message, "");
    }

    private static Copied copy(Source source, SourceFile file, File target, long completed, long total,
                               BooleanSupplier cancelled, Listener listener) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        byte[] buffer = new byte[BUFFER_SIZE];
        long copied = 0;
        try (InputStream input = source.open(file); FileOutputStream output = new FileOutputStream(target, false)) {
            if (input == null) throw new Failure(State.INCOMPLETE, "Source item could not be opened: " + file.relativePath());
            int read;
            while ((read = input.read(buffer)) != -1) {
                checkCancelled(cancelled);
                output.write(buffer, 0, read);
                digest.update(buffer, 0, read);
                copied += read;
                int percent = total <= 0 ? 0 : (int) Math.min(99, ((completed + copied) * 100) / total);
                notify(listener, State.IMPORTING, percent, file.relativePath(), completed + copied, total);
            }
            output.getFD().sync();
        } catch (Exception failure) {
            target.delete();
            throw failure;
        }
        if (copied != file.size())
            throw new Failure(State.INCOMPLETE, "Source item changed or ended early: " + file.relativePath());
        return new Copied(copied, hex(digest.digest()));
    }

    private static int validateArchive(File archive, BooleanSupplier cancelled) throws Exception {
        int count = 0;
        try (ZipFile zip = new ZipFile(archive)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            byte[] buffer = new byte[BUFFER_SIZE];
            while (entries.hasMoreElements()) {
                checkCancelled(cancelled);
                ZipEntry entry = entries.nextElement();
                if (entry.isDirectory()) continue;
                if (entry.getName().isEmpty() || entry.getName().indexOf('\0') >= 0)
                    throw new Failure(State.INVALID, "OBB contains an invalid entry name");
                try (InputStream input = zip.getInputStream(entry)) {
                    while (input.read(buffer) != -1) checkCancelled(cancelled);
                }
                count++;
            }
        } catch (Failure failure) {
            throw failure;
        } catch (InterruptedIOException interrupted) {
            throw interrupted;
        } catch (IOException invalid) {
            throw new Failure(State.INVALID, archive.getName() + " is not a readable ZIP/OBB archive");
        }
        if (count == 0) throw new Failure(State.INVALID, archive.getName() + " contains no files");
        return count;
    }

    private static String marker(Copied[] copied, int[] entryCounts) {
        StringBuilder result = new StringBuilder("format=1\npackage=").append(PACKAGE).append("\nversion=").append(VERSION).append('\n');
        for (int i = 0; i < ITEMS.length; i++) {
            Item item = ITEMS[i];
            result.append(item.markerKey).append(".bytes=").append(copied[i].bytes).append('\n')
                    .append(item.markerKey).append(".sha256=").append(copied[i].sha256).append('\n');
            if (item.archive) result.append(item.markerKey).append(".entries=").append(entryCounts[i]).append('\n');
        }
        return result.toString();
    }

    private static void publishPointer(File root, String generation) throws IOException {
        File pending = new File(root, ACTIVE + ".pending");
        writeSynced(pending, generation + "\n");
        Files.move(pending.toPath(), new File(root, ACTIVE).toPath(),
                StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    private static void checkCancelled(BooleanSupplier cancelled) throws InterruptedIOException {
        if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("thread interrupted");
        if (cancelled.getAsBoolean()) throw new InterruptedIOException("cancel requested");
    }

    private static void notify(Listener listener, State state, int percent, String item, long transferred, long total) {
        if (listener != null) listener.onProgress(state, percent, item, transferred, total);
    }

    private static String activeGeneration(File root) {
        try {
            String id = Files.readString(new File(root, ACTIVE).toPath()).trim();
            return id.matches("generation-[A-Za-z0-9-]{1,64}") ? id : "";
        } catch (Exception absent) { return ""; }
    }

    private static void writeSynced(File file, String value) throws IOException {
        try (FileOutputStream output = new FileOutputStream(file, false)) {
            output.write(value.getBytes(StandardCharsets.UTF_8));
            output.getFD().sync();
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) result.append(String.format(Locale.ROOT, "%02x", value & 0xff));
        return result.toString();
    }

    private static void deleteManagedTree(File path) {
        File[] children = path.listFiles();
        if (children != null) for (File child : children) deleteManagedTree(child);
        path.delete();
    }

    private static final class Failure extends Exception {
        final State state;
        Failure(State state, String message) { super(message); this.state = state; }
    }
}
