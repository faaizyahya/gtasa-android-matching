package id.indoroleplay.android;

import com.nvidia.devtech.RuntimeDataArchivePaths;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Enumeration;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Read-only, allowlisted APK resources bound to one validated active generation. */
public final class GenerationApkAssetProvider implements AutoCloseable {
    public static final String ASSET_FILE = "assets/assetfile.txt";
    public static final String MAIN_SCRIPT = "assets/data/script/mainV1.scm";
    public static final String SCRIPT_IMAGE = "assets/data/script/scriptv1.img";
    private static final Map<String, Integer> ALLOWLIST;
    static {
        Map<String, Integer> entries = new HashMap<>();
        entries.put(ASSET_FILE, 3_499);
        entries.put(MAIN_SCRIPT, 3_169_739);
        entries.put(SCRIPT_IMAGE, 561_152);
        ALLOWLIST = Collections.unmodifiableMap(entries);
    }
    private static final long MAX_ALLOWLIST_UNCOMPRESSED_BYTES = 4L * 1024 * 1024;
    private static final long MAX_LIVE_BYTES = 4L * 1024 * 1024;
    private static final int MAX_OPEN_HANDLES = 8;
    private static final String APK_RELATIVE_PATH = "source/" + GameDataImportTransaction.APK;

    private final RuntimeDataArchivePaths.ActiveGeneration generation;
    private final ZipFile zip;
    private final Map<String, ZipEntry> entries;
    private final Map<Integer, Handle> handles = new HashMap<>();
    private int nextHandle = 1;
    private long liveBytes;
    private boolean closed;
    private String lastError = "";

    public static GenerationApkAssetProvider openActive(File filesDir) throws IOException {
        return openActive(filesDir, GtaSa210PinnedInputs.EXPECTED);
    }

    /** Constructor used by the native bridge through the existing Activity instance. */
    public GenerationApkAssetProvider(File filesDir) throws IOException {
        this(requireActive(filesDir), GtaSa210PinnedInputs.EXPECTED);
    }

    static GenerationApkAssetProvider openActive(File filesDir,
            GameDataImportTransaction.PinnedInputs pins) throws IOException {
        return new GenerationApkAssetProvider(requireActive(filesDir), pins);
    }

    private static RuntimeDataArchivePaths.ActiveGeneration requireActive(File filesDir) throws IOException {
        RuntimeDataArchivePaths.ActiveGeneration active = RuntimeDataArchivePaths.resolveActiveGeneration(filesDir);
        if (active == null) throw new IOException("No valid active READY generation");
        return active;
    }

    private GenerationApkAssetProvider(RuntimeDataArchivePaths.ActiveGeneration active,
            GameDataImportTransaction.PinnedInputs pins) throws IOException {
        if (pins == null || pins.apk() == null || pins.mainObb() == null || pins.patchObb() == null)
            throw new IOException("Pinned generation inputs are unavailable");
        generation = active;
        validateMarker(active.root(), pins);
        File sourceDirectory = new File(active.root(), "source");
        File apkPath = new File(active.root(), APK_RELATIVE_PATH);
        if (Files.isSymbolicLink(sourceDirectory.toPath()) || Files.isSymbolicLink(apkPath.toPath()))
            throw new IOException("Active generation APK path must not contain symbolic links");
        File apk = apkPath.getCanonicalFile();
        if (!apk.toPath().startsWith(active.root().toPath()) || !apk.isFile()
                || apk.length() != pins.apk().size() || !sha256(apk).equalsIgnoreCase(pins.apk().sha256()))
            throw new IOException("Active generation APK failed pinned integrity validation");
        zip = new ZipFile(apk);
        try {
            entries = validateIndex(zip);
        } catch (IOException invalid) {
            zip.close();
            throw invalid;
        }
    }

    public String generationId() { return generation.id(); }

    /** Returns a positive opaque handle; zero means missing, invalid, closed, or resource-limited. */
    public synchronized int openEntry(String name) {
        if (closed) return fail("provider is closed");
        Integer expectedSize = ALLOWLIST.get(name);
        ZipEntry entry = entries.get(name);
        if (expectedSize == null || entry == null) return fail("entry is not in the reviewed allowlist");
        if (handles.size() >= MAX_OPEN_HANDLES || liveBytes + expectedSize > MAX_LIVE_BYTES)
            return fail("open resource limit exceeded");
        try {
            byte[] content = readAndVerify(entry, expectedSize);
            int id = nextHandle++;
            if (id <= 0) { nextHandle = 1; while (handles.containsKey(nextHandle)) nextHandle++; id = nextHandle++; }
            handles.put(id, new Handle(content));
            liveBytes += content.length;
            lastError = "";
            return id;
        } catch (IOException invalid) {
            return fail("entry content failed size or CRC validation");
        }
    }

    /** Copies at most length bytes, returning -1 for invalid handle or arguments. */
    public synchronized int readEntry(int id, byte[] destination, int offset, int length) {
        Handle handle = handles.get(id);
        if (closed || handle == null || destination == null || offset < 0 || length < 0
                || offset > destination.length || length > destination.length - offset)
            return failRead("invalid read request");
        int count = (int) Math.min((long) length, handle.bytes.length - handle.position);
        if (count > 0) System.arraycopy(handle.bytes, (int) handle.position, destination, offset, count);
        handle.position += count;
        lastError = "";
        return count;
    }

    /** whence: 0=start, 1=current, 2=end; returns -1 when the target is out of bounds. */
    public synchronized long seekEntry(int id, long offset, int whence) {
        Handle handle = handles.get(id);
        if (closed || handle == null) return failLong("invalid handle");
        long base = switch (whence) { case 0 -> 0L; case 1 -> handle.position; case 2 -> handle.bytes.length; default -> -1L; };
        if (base < 0 || (offset > 0 && base > Long.MAX_VALUE - offset)
                || (offset < 0 && base < Long.MIN_VALUE - offset)) return failLong("invalid seek origin or overflow");
        long target = base + offset;
        if (target < 0 || target > handle.bytes.length) return failLong("seek outside entry bounds");
        handle.position = target;
        lastError = "";
        return target;
    }

    public synchronized long tellEntry(int id) {
        Handle h = handles.get(id);
        return closed || h == null ? failLong("invalid handle") : h.position;
    }

    public synchronized long sizeEntry(int id) {
        Handle h = handles.get(id);
        return closed || h == null ? failLong("invalid handle") : h.bytes.length;
    }

    public synchronized boolean eofEntry(int id) {
        Handle h = handles.get(id);
        return closed || h == null || h.position >= h.bytes.length;
    }

    public synchronized void closeEntry(int id) {
        Handle h = handles.remove(id);
        if (h != null) liveBytes -= h.bytes.length;
    }

    public synchronized String lastError() { return lastError; }

    @Override public synchronized void close() {
        if (closed) return;
        closed = true;
        handles.clear();
        liveBytes = 0;
        try { zip.close(); } catch (IOException ignored) { }
    }

    private Map<String, ZipEntry> validateIndex(ZipFile file) throws IOException {
        Map<String, ZipEntry> found = new HashMap<>();
        Set<String> names = new HashSet<>();
        Set<String> foldedNames = new HashSet<>();
        long aggregateBytes = 0;
        Enumeration<? extends ZipEntry> all = file.entries();
        while (all.hasMoreElements()) {
            ZipEntry entry = all.nextElement();
            String name = entry.getName();
            if (!validName(name) || !names.add(name)
                    || !foldedNames.add(name.toLowerCase(Locale.ROOT)))
                throw new IOException("APK has invalid, duplicate, or ambiguous ZIP entry names");
            Integer expected = ALLOWLIST.get(name);
            if (expected == null) continue;
            aggregateBytes += expected;
            if (aggregateBytes > MAX_ALLOWLIST_UNCOMPRESSED_BYTES)
                throw new IOException("Reviewed APK asset aggregate exceeds configured limit");
            if ((entry.getMethod() != ZipEntry.STORED && entry.getMethod() != ZipEntry.DEFLATED)
                    || entry.isDirectory() || entry.getSize() != expected || entry.getCrc() < 0)
                throw new IOException("Allowlisted APK entry metadata is invalid");
            found.put(name, entry);
        }
        if (found.size() != ALLOWLIST.size()) throw new IOException("APK is missing a reviewed asset entry");
        return Collections.unmodifiableMap(found);
    }

    private byte[] readAndVerify(ZipEntry entry, int expectedSize) throws IOException {
        byte[] content = new byte[expectedSize];
        CRC32 crc = new CRC32();
        int position = 0;
        try (InputStream input = zip.getInputStream(entry)) {
            byte[] chunk = new byte[16 * 1024];
            int read;
            while ((read = input.read(chunk)) != -1) {
                if (read > expectedSize - position) throw new IOException("entry exceeds configured bound");
                System.arraycopy(chunk, 0, content, position, read);
                crc.update(chunk, 0, read);
                position += read;
            }
        }
        if (position != expectedSize || crc.getValue() != entry.getCrc())
            throw new IOException("entry size or CRC does not match ZIP directory");
        return content;
    }

    private static boolean validName(String name) {
        if (name == null || name.isEmpty() || name.startsWith("/") || name.indexOf('\\') >= 0
                || name.indexOf('\0') >= 0) return false;
        String[] parts = name.split("/", -1);
        for (int index = 0; index < parts.length; index++) {
            String part = parts[index];
            if (part.isEmpty() && !(index == parts.length - 1 && name.endsWith("/"))) return false;
            if (part.equals(".") || part.equals("..")) return false;
            for (int i = 0; i < part.length(); i++) if (Character.isISOControl(part.charAt(i))) return false;
        }
        return true;
    }

    private static void validateMarker(File root, GameDataImportTransaction.PinnedInputs pins) throws IOException {
        File marker = new File(root, "READY");
        Map<String, String> values = new HashMap<>();
        try {
            for (String line : Files.readAllLines(marker.toPath())) {
                int equals = line.indexOf('=');
                if (equals < 1 || values.put(line.substring(0, equals), line.substring(equals + 1)) != null)
                    throw new IOException("READY marker is malformed");
            }
        } catch (IOException invalid) { throw new IOException("Active generation READY marker is unreadable", invalid); }
        if (!"1".equals(values.get("format")) || !GameDataImportTransaction.PACKAGE.equals(values.get("package"))
                || !GameDataImportTransaction.VERSION.equals(values.get("version"))
                || !pinMatches(values, "apk", pins.apk()) || !pinMatches(values, "main", pins.mainObb())
                || !pinMatches(values, "patch", pins.patchObb()))
            throw new IOException("Active generation READY marker does not match production pins");
    }

    private static boolean pinMatches(Map<String, String> values, String key, GameDataImportTransaction.PinnedInput pin) {
        return Long.toString(pin.size()).equals(values.get(key + ".bytes"))
                && pin.sha256().equalsIgnoreCase(values.get(key + ".sha256"));
    }

    private static String sha256(File file) throws IOException {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (InputStream input = Files.newInputStream(file.toPath())) {
                byte[] buffer = new byte[64 * 1024];
                int read;
                while ((read = input.read(buffer)) != -1) digest.update(buffer, 0, read);
            }
            StringBuilder result = new StringBuilder(64);
            for (byte b : digest.digest()) result.append(String.format(Locale.ROOT, "%02x", b & 0xff));
            return result.toString();
        } catch (java.security.NoSuchAlgorithmException impossible) { throw new AssertionError(impossible); }
    }

    private int fail(String error) { lastError = error; return 0; }
    private int failRead(String error) { lastError = error; return -1; }
    private long failLong(String error) { lastError = error; return -1; }
    private static final class Handle { final byte[] bytes; long position; Handle(byte[] bytes) { this.bytes = bytes; } }
}
