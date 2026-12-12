package id.indoroleplay.android;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.StatFs;
import android.provider.DocumentsContract;
import android.database.Cursor;

import com.nvidia.devtech.RuntimeDataArchivePaths;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.Enumeration;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Local-only SAF importer for the documented GTA SA Android 2.10 APK/OBB arrangement. */
public final class GameDataManager {
    public enum State { NOT_IMPORTED, IMPORTING, VALIDATING, READY, INVALID, INCOMPLETE,
        INSUFFICIENT_STORAGE, CANCELLED }
    public interface Listener { void onUpdate(State state, int percent, String message); }

    private static final String APK_NAME = "gtasa-v2.10.apk";
    private static final String PACKAGE_NAME = "com.rockstargames.gtasa";
    private static final String VERSION_NAME = "2.10";
    private static final String MAIN_OBB = "main.8.com.rockstargames.gtasa.obb";
    private static final String PATCH_OBB = "patch.8.com.rockstargames.gtasa.obb";
    private static final String OBB_PACKAGE_DIR = "data/oob/com.rockstargames.gtasa";
    private static final String ACTIVE_POINTER = "active-generation";
    private static final String FORMAT_VERSION = "1";
    private static final int BUFFER_SIZE = 64 * 1024;

    private final Context context;
    private final File root;
    private final ExecutorService worker = Executors.newSingleThreadExecutor(r -> {
        Thread thread = new Thread(r, "indoroleplay-data-import");
        thread.setDaemon(true);
        return thread;
    });
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final AtomicBoolean cancelRequested = new AtomicBoolean();
    private volatile State state;
    private volatile String message;
    private volatile boolean importing;
    private boolean publicationCommitted;

    public GameDataManager(Context context) {
        this.context = context.getApplicationContext();
        this.root = new File(this.context.getFilesDir(), "game-data");
        recoverIncompleteStages();
        this.state = hasValidActiveGeneration() ? State.READY : State.NOT_IMPORTED;
        this.message = state == State.READY ? "Imported data is available" : "Import your own GTA SA 2.10 files";
    }

    public State state() { return state; }
    public String message() { return message; }
    public boolean isReady() { return state == State.READY && hasValidActiveGeneration(); }

    public synchronized boolean importFromTree(Uri treeUri, Listener listener) {
        if (treeUri == null || importing) return false;
        importing = true;
        publicationCommitted = false;
        cancelRequested.set(false);
        worker.execute(() -> importWorker(treeUri, listener));
        return true;
    }

    public synchronized void cancelImport() {
        if (importing && !publicationCommitted) cancelRequested.set(true);
    }

    public String archivePath(int type) {
        return RuntimeDataArchivePaths.resolve(context.getFilesDir(), type);
    }

    private void importWorker(Uri treeUri, Listener listener) {
        File stage = null;
        try {
            update(listener, State.IMPORTING, 0, "Preparing selected folder");
            ContentResolver resolver = context.getContentResolver();
            resolver.takePersistableUriPermission(treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            DocumentRef apk = child(resolver, treeUri, DocumentsContract.getTreeDocumentId(treeUri), APK_NAME);
            DocumentRef data = child(resolver, treeUri, DocumentsContract.getTreeDocumentId(treeUri), "data");
            DocumentRef oob = child(resolver, treeUri, data.id, "oob");
            DocumentRef game = child(resolver, treeUri, oob.id, PACKAGE_NAME);
            DocumentRef main = child(resolver, treeUri, game.id, MAIN_OBB);
            DocumentRef patch = child(resolver, treeUri, game.id, PATCH_OBB);
            long incomingBytes;
            try {
                incomingBytes = Math.addExact(Math.addExact(requireSize(apk), requireSize(main)), requireSize(patch));
            } catch (ArithmeticException overflow) {
                throw new ImportFailure(State.INVALID, "Selected runtime-data sizes exceed supported limits");
            }
            ensureNotCancelled();

            if (!root.isDirectory() && !root.mkdirs()) throw new ImportFailure(State.INVALID, "App-private data directory cannot be created");
            long available = new StatFs(root.getAbsolutePath()).getAvailableBytes();
            if (incomingBytes > available)
                throw new ImportFailure(State.INSUFFICIENT_STORAGE,
                        "Need " + incomingBytes + " bytes; app-private storage has " + available + " bytes available");

            File generations = new File(root, "generations");
            if (!generations.isDirectory() && !generations.mkdirs())
                throw new ImportFailure(State.INVALID, "Generation storage cannot be created");
            String generation = "generation-" + UUID.randomUUID();
            stage = new File(generations, ".staging-" + generation.substring("generation-".length()));
            if (!stage.mkdir()) throw new ImportFailure(State.INVALID, "Import staging directory cannot be created");

            File sourceDir = new File(stage, "source");
            File obbDir = new File(stage, OBB_PACKAGE_DIR);
            if (!sourceDir.mkdirs() || !obbDir.mkdirs())
                throw new ImportFailure(State.INVALID, "Import directory structure cannot be created");
            File apkFile = new File(sourceDir, APK_NAME);
            File mainFile = new File(obbDir, MAIN_OBB);
            File patchFile = new File(obbDir, PATCH_OBB);

            DigestResult apkDigest = copy(resolver, treeUri, apk, apkFile, 0, incomingBytes, listener);
            DigestResult mainDigest = copy(resolver, treeUri, main, mainFile, apkDigest.bytes, incomingBytes, listener);
            DigestResult patchDigest = copy(resolver, treeUri, patch, patchFile,
                    apkDigest.bytes + mainDigest.bytes, incomingBytes, listener);
            ensureNotCancelled();

            update(listener, State.VALIDATING, 99, "Checking package metadata and OBB archives");
            validateApk(apkFile);
            int mainEntries = validateArchive(mainFile);
            int patchEntries = validateArchive(patchFile);
            ensureNotCancelled();

            String marker = "format=" + FORMAT_VERSION + "\npackage=" + PACKAGE_NAME + "\nversion=" + VERSION_NAME
                    + "\napk.bytes=" + apkDigest.bytes + "\napk.sha256=" + apkDigest.sha256
                    + "\nmain.bytes=" + mainDigest.bytes + "\nmain.sha256=" + mainDigest.sha256
                    + "\nmain.entries=" + mainEntries + "\npatch.bytes=" + patchDigest.bytes
                    + "\npatch.sha256=" + patchDigest.sha256 + "\npatch.entries=" + patchEntries + "\n";
            File pendingMarker = new File(stage, "READY.pending");
            writeSynced(pendingMarker, marker);
            Files.move(pendingMarker.toPath(), new File(stage, "READY").toPath(), StandardCopyOption.ATOMIC_MOVE);

            File published = new File(generations, generation);
            Files.move(stage.toPath(), published.toPath(), StandardCopyOption.ATOMIC_MOVE);
            stage = null;
            ensureNotCancelled();
            synchronized (this) {
                ensureNotCancelled();
                publishActiveGeneration(generation);
                publicationCommitted = true;
            }
            state = State.READY;
            message = "GTA SA 2.10 package identity and both OBB archives validated; no publisher hash was available";
            update(listener, state, 100, message);
        } catch (ImportFailure failure) {
            boolean previousReady = hasValidActiveGeneration();
            state = previousReady ? State.READY : failure.state;
            message = previousReady
                    ? failure.getMessage() + "; previous validated data remains active"
                    : failure.getMessage();
            update(listener, state, 0, message);
        } catch (SecurityException revoked) {
            boolean previousReady = hasValidActiveGeneration();
            state = previousReady ? State.READY : State.INCOMPLETE;
            message = previousReady
                    ? "Folder access was revoked; previous validated data remains active"
                    : "Folder access was revoked; select the runtime folder again";
            update(listener, state, 0, message);
        } catch (Exception failure) {
            boolean previousReady = hasValidActiveGeneration();
            state = previousReady ? State.READY : (cancelRequested.get() ? State.CANCELLED : State.INVALID);
            message = previousReady
                    ? "Import failed; previous validated data remains active: " + safeMessage(failure)
                    : (cancelRequested.get() ? "Import cancelled; the previous generation is unchanged"
                    : safeMessage(failure));
            update(listener, state, 0, message);
        } finally {
            if (stage != null) deleteManagedTree(stage);
            synchronized (this) { importing = false; }
        }
    }

    private DigestResult copy(ContentResolver resolver, Uri tree, DocumentRef source, File target,
                              long completed, long total, Listener listener) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        long copied = 0;
        byte[] buffer = new byte[BUFFER_SIZE];
        try (InputStream input = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, source.id));
             FileOutputStream output = new FileOutputStream(target, false)) {
            if (input == null) throw new ImportFailure(State.INCOMPLETE, source.name + " could not be opened");
            int read;
            while ((read = input.read(buffer)) != -1) {
                ensureNotCancelled();
                output.write(buffer, 0, read);
                digest.update(buffer, 0, read);
                copied += read;
                int percent = total <= 0 ? 0 : (int) Math.min(99, ((completed + copied) * 100) / total);
                update(listener, State.IMPORTING, percent, "Copying " + source.name + " (" + copied + " bytes)");
            }
            output.getFD().sync();
        } catch (Exception failure) {
            target.delete();
            throw failure;
        }
        if (copied != source.size) throw new ImportFailure(State.INCOMPLETE,
                source.name + " changed or ended early (expected " + source.size + " bytes, copied " + copied + ")");
        return new DigestResult(copied, hex(digest.digest()));
    }

    private void validateApk(File apk) throws ImportFailure {
        PackageManager manager = context.getPackageManager();
        PackageInfo info = manager.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
        if (info == null || !PACKAGE_NAME.equals(info.packageName))
            throw new ImportFailure(State.INVALID, "APK package must be " + PACKAGE_NAME);
        if (!VERSION_NAME.equals(info.versionName))
            throw new ImportFailure(State.INVALID, "APK versionName must be " + VERSION_NAME
                    + "; received " + info.versionName);
    }

    private int validateArchive(File archive) throws ImportFailure {
        int count = 0;
        try (ZipFile zip = new ZipFile(archive)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            byte[] buffer = new byte[BUFFER_SIZE];
            while (entries.hasMoreElements()) {
                ensureNotCancelled();
                ZipEntry entry = entries.nextElement();
                if (entry.isDirectory()) continue;
                if (entry.getName().isEmpty() || entry.getName().indexOf('\0') >= 0)
                    throw new ImportFailure(State.INVALID, archive.getName() + " contains an invalid entry name");
                try (InputStream input = zip.getInputStream(entry)) {
                    while (input.read(buffer) != -1) ensureNotCancelled();
                }
                count++;
            }
        } catch (ImportFailure failure) {
            throw failure;
        } catch (Exception invalid) {
            throw new ImportFailure(State.INVALID, archive.getName() + " is not a readable ZIP/OBB archive");
        }
        if (count == 0) throw new ImportFailure(State.INVALID, archive.getName() + " contains no files");
        return count;
    }

    private boolean hasValidActiveGeneration() {
        File main = new File(archivePath(RuntimeDataArchivePaths.DATA_MAIN));
        File patch = new File(archivePath(RuntimeDataArchivePaths.DATA_PATCH));
        return !archivePath(RuntimeDataArchivePaths.DATA_MAIN).isEmpty()
                && !archivePath(RuntimeDataArchivePaths.DATA_PATCH).isEmpty()
                && main.isFile() && patch.isFile();
    }

    private void publishActiveGeneration(String generation) throws Exception {
        File temporary = new File(root, ACTIVE_POINTER + ".pending");
        writeSynced(temporary, generation + "\n");
        Files.move(temporary.toPath(), new File(root, ACTIVE_POINTER).toPath(),
                StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    private void recoverIncompleteStages() {
        File generations = new File(root, "generations");
        File[] entries = generations.listFiles();
        if (entries == null) return;
        for (File entry : entries) {
            if (entry.isDirectory() && entry.getName().startsWith(".staging-")) deleteManagedTree(entry);
        }
        new File(root, ACTIVE_POINTER + ".pending").delete();
    }

    private DocumentRef child(ContentResolver resolver, Uri tree, String parentId, String name) throws Exception {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        String[] projection = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_SIZE};
        try (Cursor cursor = resolver.query(children, projection, null, null, null)) {
            if (cursor == null) throw new ImportFailure(State.INCOMPLETE, "Selected folder could not be listed");
            while (cursor.moveToNext()) {
                String display = cursor.getString(1);
                if (name.equals(display)) {
                    long size = cursor.isNull(2) ? -1 : cursor.getLong(2);
                    return new DocumentRef(cursor.getString(0), display, size);
                }
            }
        }
        throw new ImportFailure(State.INCOMPLETE, "Missing required item: " + name);
    }

    private static long requireSize(DocumentRef item) throws ImportFailure {
        if (item.size <= 0) throw new ImportFailure(State.INVALID, item.name + " has unknown or empty size");
        return item.size;
    }

    private void ensureNotCancelled() throws ImportFailure {
        if (cancelRequested.get()) throw new ImportFailure(State.CANCELLED, "Import cancelled; the previous generation is unchanged");
    }

    private void update(Listener listener, State next, int percent, String detail) {
        state = next;
        message = detail;
        if (listener != null) mainHandler.post(() -> listener.onUpdate(next, percent, detail));
    }

    private static void writeSynced(File file, String value) throws IOException {
        try (FileOutputStream output = new FileOutputStream(file, false)) {
            output.write(value.getBytes(StandardCharsets.UTF_8));
            output.getFD().sync();
        }
    }

    private static String safeMessage(Exception failure) {
        String type = failure.getClass().getSimpleName();
        if (type.isBlank()) return "Runtime data import failed";
        return "Runtime data import failed (" + type + ")";
    }

    private static String hex(byte[] bytes) {
        StringBuilder value = new StringBuilder(bytes.length * 2);
        for (byte item : bytes) value.append(String.format(Locale.ROOT, "%02x", item & 0xff));
        return value.toString();
    }

    private static void deleteManagedTree(File path) {
        File[] children = path.listFiles();
        if (children != null) for (File child : children) deleteManagedTree(child);
        path.delete();
    }

    private static final class DocumentRef {
        final String id; final String name; final long size;
        DocumentRef(String id, String name, long size) { this.id = id; this.name = name; this.size = size; }
    }
    private record DigestResult(long bytes, String sha256) { }
    private static final class ImportFailure extends Exception {
        final State state;
        ImportFailure(State state, String message) { super(message); this.state = state; }
    }
}
