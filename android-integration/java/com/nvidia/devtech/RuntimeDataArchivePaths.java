package com.nvidia.devtech;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;
import java.util.regex.Pattern;

/** Resolves the engine's documented DataMain/DataPatch OBB inputs in app-private storage. */
public final class RuntimeDataArchivePaths {
    public static final int DATA_MAIN = 1;
    public static final int DATA_PATCH = 2;
    private static final Pattern GENERATION = Pattern.compile("generation-[A-Za-z0-9-]{1,64}");
    private static final String PACKAGE_DIR = "data/oob/com.rockstargames.gtasa";
    private static final String MAIN = "main.8.com.rockstargames.gtasa.obb";
    private static final String PATCH = "patch.8.com.rockstargames.gtasa.obb";

    private RuntimeDataArchivePaths() { }

    /** Identity and root of the single active, READY generation. Does not select a fallback generation. */
    public record ActiveGeneration(String id, File root) { }

    public static ActiveGeneration resolveActiveGeneration(File filesDir) {
        if (filesDir == null) return null;
        try {
            File root = new File(filesDir, "game-data").getCanonicalFile();
            File pointer = new File(root, "active-generation");
            if (Files.isSymbolicLink(pointer.toPath()) || !pointer.isFile()
                    || pointer.length() <= 0 || pointer.length() > 80) return null;
            String generation = Files.readString(pointer.toPath()).trim();
            if (!GENERATION.matcher(generation).matches()) return null;
            File generations = new File(root, "generations").getCanonicalFile();
            File generationPath = new File(generations, generation);
            if (Files.isSymbolicLink(generationPath.toPath()) || !generationPath.isDirectory()) return null;
            File generationRoot = generationPath.getCanonicalFile();
            if (!root.equals(generations.getParentFile()) || !generationRoot.toPath().startsWith(generations.toPath()))
                return null;
            File markerPath = new File(generationRoot, "READY");
            if (Files.isSymbolicLink(markerPath.toPath())) return null;
            File marker = markerPath.getCanonicalFile();
            if (!marker.isFile() || marker.length() <= 0 || marker.length() > 4096
                    || !marker.toPath().startsWith(generationRoot.toPath()) || !validMarker(marker, generationRoot))
                return null;
            return new ActiveGeneration(generation, generationRoot);
        } catch (Exception invalid) {
            return null;
        }
    }

    /** Returns an empty path for missing, incomplete, corrupt-marker, or unknown archive input. */
    public static String resolve(File filesDir, int archiveType) {
        if (filesDir == null || (archiveType != DATA_MAIN && archiveType != DATA_PATCH)) return "";
        try {
            ActiveGeneration active = resolveActiveGeneration(filesDir);
            if (active == null) return "";
            File generationRoot = active.root();
            File marker = new File(generationRoot, "READY").getCanonicalFile();
            String filename = archiveType == DATA_MAIN ? MAIN : PATCH;
            File archive = new File(generationRoot, PACKAGE_DIR + "/" + filename).getCanonicalFile();
            if (!archive.toPath().startsWith(generationRoot.toPath()) || !archive.isFile() || archive.length() <= 0)
                return "";
            return archive.getAbsolutePath();
        } catch (Exception invalid) {
            return "";
        }
    }

    private static boolean validMarker(File marker, File generationRoot) throws Exception {
        Map<String, String> values = new HashMap<>();
        for (String line : Files.readAllLines(marker.toPath(), StandardCharsets.UTF_8)) {
            int separator = line.indexOf('=');
            if (separator <= 0 || separator == line.length() - 1) return false;
            String key = line.substring(0, separator);
            if (values.put(key, line.substring(separator + 1)) != null) return false;
        }
        if (!("1".equals(values.get("format"))
                && "com.rockstargames.gtasa".equals(values.get("package"))
                && "2.10".equals(values.get("version")))) return false;
        File apk = new File(generationRoot, "source/gtasa-v2.10.apk");
        File main = new File(generationRoot, PACKAGE_DIR + "/" + MAIN);
        File patch = new File(generationRoot, PACKAGE_DIR + "/" + PATCH);
        return matches(values, "apk", apk, false, generationRoot)
                && matches(values, "main", main, true, generationRoot)
                && matches(values, "patch", patch, true, generationRoot);
    }

    private static boolean matches(Map<String, String> values, String prefix, File file,
                                   boolean requireEntries, File generationRoot) throws Exception {
        file = file.getCanonicalFile();
        if (!file.toPath().startsWith(generationRoot.toPath())) return false;
        String bytes = values.get(prefix + ".bytes");
        String hash = values.get(prefix + ".sha256");
        return file.isFile() && file.length() > 0 && Long.toString(file.length()).equals(bytes)
                && hash != null && hash.matches("[0-9a-f]{64}")
                && (!requireEntries || positive(values.get(prefix + ".entries")));
    }

    private static boolean positive(String value) {
        try { return Long.parseLong(value) > 0; }
        catch (NumberFormatException invalid) { return false; }
    }
}
