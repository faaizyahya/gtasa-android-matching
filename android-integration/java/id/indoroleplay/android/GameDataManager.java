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
import java.io.IOException;
import java.io.InputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

/** Android SAF adapter for the platform-neutral runtime-data import transaction. */
public final class GameDataManager {
    public enum State { NOT_IMPORTED, IMPORTING, VALIDATING, READY, INVALID, INCOMPLETE,
        INSUFFICIENT_STORAGE, CANCELLED }
    public interface Listener { void onUpdate(State state, int percent, String message); }

    private final Context context;
    private final File filesDir;
    private final ExecutorService worker = Executors.newSingleThreadExecutor(r -> {
        Thread thread = new Thread(r, "indoroleplay-data-import");
        thread.setDaemon(true);
        return thread;
    });
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final AtomicBoolean cancelRequested = new AtomicBoolean();
    private final GameDataImportTransaction.ImportGate gate = new GameDataImportTransaction.ImportGate();
    private final Object commitLock = new Object();
    private volatile State state;
    private volatile String message;

    public GameDataManager(Context context) {
        this.context = context.getApplicationContext();
        this.filesDir = this.context.getFilesDir();
        GameDataImportTransaction.recover(filesDir);
        this.state = isReady() ? State.READY : State.NOT_IMPORTED;
        this.message = state == State.READY ? "Imported data is available" : "Import your own GTA SA 2.10 files";
    }

    public State state() { return state; }
    public String message() { return message; }
    public boolean isReady() { return GameDataImportTransaction.isReady(filesDir); }

    public boolean importFromTree(Uri treeUri, Listener listener) {
        if (treeUri == null || !gate.tryEnter()) return false;
        cancelRequested.set(false);
        state = State.IMPORTING;
        message = "Preparing selected folder";
        try {
            worker.execute(() -> importWorker(treeUri, listener));
            return true;
        } catch (RuntimeException rejected) {
            gate.leave();
            state = isReady() ? State.READY : State.INVALID;
            message = "Runtime data import could not be scheduled";
            publish(listener, state, 0, message);
            return false;
        }
    }

    public void cancelImport() {
        synchronized (commitLock) {
            if (gate.isActive()) cancelRequested.set(true);
        }
    }

    public String archivePath(int type) {
        return RuntimeDataArchivePaths.resolve(filesDir, type);
    }

    private void importWorker(Uri treeUri, Listener listener) {
        try {
            ContentResolver resolver = context.getContentResolver();
            resolver.takePersistableUriPermission(treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            SafSource source = new SafSource(resolver, treeUri);
            GameDataImportTransaction transaction = new GameDataImportTransaction();
            GameDataImportTransaction.Result result = transaction.run(filesDir, source,
                    this::inspectApk,
                    () -> new StatFs(filesDir.getAbsolutePath()).getAvailableBytes(),
                    cancelRequested::get, commitLock,
                    (next, percent, item, transferred, total) -> {
                        State appState = map(next);
                        String detail = item + " — " + transferred + "/" + total + " bytes";
                        update(listener, appState, percent, detail);
                    });
            state = map(result.state());
            message = result.message();
            publish(listener, state, state == State.READY ? 100 : 0, message);
        } catch (SecurityException revoked) {
            boolean activeDataReady = isReady();
            state = State.INCOMPLETE;
            message = activeDataReady ? "Folder access was revoked; previous validated data remains active"
                    : "Folder access was revoked; select the runtime folder again";
            publish(listener, state, 0, message);
        } catch (Exception failure) {
            boolean activeDataReady = isReady();
            state = State.INVALID;
            message = activeDataReady ? "Import failed; previous validated data remains active"
                    : "Runtime data import failed (" + failure.getClass().getSimpleName() + ")";
            publish(listener, state, 0, message);
        } finally {
            gate.leave();
        }
    }

    private GameDataImportTransaction.ApkIdentity inspectApk(File apk) throws Exception {
        PackageManager manager = context.getPackageManager();
        PackageInfo info = manager.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
        return info == null ? null : new GameDataImportTransaction.ApkIdentity(info.packageName, info.versionName);
    }

    private void update(Listener listener, State next, int percent, String detail) {
        state = next;
        message = detail;
        publish(listener, next, percent, detail);
    }

    private void publish(Listener listener, State next, int percent, String detail) {
        if (listener != null) mainHandler.post(() -> listener.onUpdate(next, percent, detail));
    }

    private static State map(GameDataImportTransaction.State state) {
        return switch (state) {
            case IMPORTING -> State.IMPORTING;
            case VALIDATING -> State.VALIDATING;
            case READY -> State.READY;
            case INVALID -> State.INVALID;
            case INCOMPLETE -> State.INCOMPLETE;
            case INSUFFICIENT_STORAGE -> State.INSUFFICIENT_STORAGE;
            case CANCELLED -> State.CANCELLED;
        };
    }

    private static final class SafSource implements GameDataImportTransaction.Source {
        private final ContentResolver resolver;
        private final Uri tree;
        private final String rootId;

        SafSource(ContentResolver resolver, Uri tree) {
            this.resolver = resolver;
            this.tree = tree;
            this.rootId = DocumentsContract.getTreeDocumentId(tree);
        }

        @Override public GameDataImportTransaction.SourceFile find(String relativePath) throws IOException {
            String[] segments = relativePath.split("/");
            String parentId = rootId;
            DocumentRef found = null;
            for (int index = 0; index < segments.length; index++) {
                found = child(parentId, segments[index]);
                if (found == null) return null;
                boolean directory = DocumentsContract.Document.MIME_TYPE_DIR.equals(found.mimeType);
                if (index < segments.length - 1 && !directory)
                    throw new IOException("Required folder is not a directory: " + segments[index]);
                if (index == segments.length - 1 && directory)
                    throw new IOException("Required file is a directory: " + segments[index]);
                parentId = found.id;
            }
            if (found == null) return null;
            return new GameDataImportTransaction.SourceFile(relativePath, found.size, found);
        }

        @Override public InputStream open(GameDataImportTransaction.SourceFile file) throws IOException {
            DocumentRef document = (DocumentRef) file.token();
            return resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, document.id));
        }

        private DocumentRef child(String parentId, String name) throws IOException {
            Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
            String[] projection = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                    DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_SIZE,
                    DocumentsContract.Document.COLUMN_MIME_TYPE};
            try (Cursor cursor = resolver.query(children, projection, null, null, null)) {
                if (cursor == null) throw new IOException("Selected folder could not be listed");
                while (cursor.moveToNext()) {
                    if (name.equals(cursor.getString(1))) {
                        long size = cursor.isNull(2) ? -1 : cursor.getLong(2);
                        return new DocumentRef(cursor.getString(0), size, cursor.getString(3));
                    }
                }
            } catch (SecurityException revoked) {
                throw revoked;
            } catch (RuntimeException failure) {
                throw new IOException("Selected folder could not be read", failure);
            }
            return null;
        }
    }

    private record DocumentRef(String id, long size, String mimeType) { }
}
