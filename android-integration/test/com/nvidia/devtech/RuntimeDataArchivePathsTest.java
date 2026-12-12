package com.nvidia.devtech;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

/** Synthetic host tests for the app-private OBB publication contract. */
public final class RuntimeDataArchivePathsTest {
    private static final String MAIN = "main.8.com.rockstargames.gtasa.obb";
    private static final String PATCH = "patch.8.com.rockstargames.gtasa.obb";

    public static void main(String[] args) throws Exception {
        Path sandbox = Files.createTempDirectory("irp-archive-paths-");
        try {
            File filesDir = sandbox.toFile();
            check("missing pointer is not ready", RuntimeDataArchivePaths.resolve(filesDir,
                    RuntimeDataArchivePaths.DATA_MAIN).isEmpty());
            Path generation = createGeneration(filesDir, "generation-test-1");
            writePointer(filesDir, "generation-test-1\n");
            String main = RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_MAIN);
            String patch = RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_PATCH);
            check("main OBB resolves beneath published generation", main.equals(generation.resolve("data/oob/com.rockstargames.gtasa").resolve(MAIN).toFile().getCanonicalPath()));
            check("patch OBB resolves beneath published generation", patch.equals(generation.resolve("data/oob/com.rockstargames.gtasa").resolve(PATCH).toFile().getCanonicalPath()));
            check("repeated resolution is stable", main.equals(RuntimeDataArchivePaths.resolve(filesDir,
                    RuntimeDataArchivePaths.DATA_MAIN)));
            Path replacement = createGeneration(filesDir, "generation-test-2");
            writePointer(filesDir, "generation-test-2\n");
            check("atomic pointer replacement selects the complete new generation",
                    RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_MAIN)
                            .equals(replacement.resolve("data/oob/com.rockstargames.gtasa").resolve(MAIN).toFile().getCanonicalPath()));
            check("old generation remains intact after replacement", Files.isRegularFile(
                    generation.resolve("data/oob/com.rockstargames.gtasa").resolve(MAIN)));
            check("unknown FileMgr type rejected", RuntimeDataArchivePaths.resolve(filesDir, 0).isEmpty());
            check("traversal pointer rejected", rejectPointer(filesDir, "../../outside"));
            writePointer(filesDir, "generation-test-2\n");
            Files.writeString(replacement.resolve("READY"), "format=1\npackage=com.rockstargames.gtasa\n", StandardCharsets.UTF_8);
            check("incomplete marker rejected", RuntimeDataArchivePaths.resolve(filesDir,
                    RuntimeDataArchivePaths.DATA_MAIN).isEmpty());
            writePointer(filesDir, "generation-test-2\n");
            replacement.resolve("data/oob/com.rockstargames.gtasa").resolve(PATCH).toFile().delete();
            check("missing companion OBB rejects generation", RuntimeDataArchivePaths.resolve(filesDir,
                    RuntimeDataArchivePaths.DATA_MAIN).isEmpty());
            System.out.println("RuntimeDataArchivePathsTest: 10 synthetic checks passed");
        } finally {
            deleteTree(sandbox);
        }
    }

    private static Path createGeneration(File filesDir, String id) throws Exception {
        Path root = filesDir.toPath().resolve("game-data/generations").resolve(id);
        Path obb = root.resolve("data/oob/com.rockstargames.gtasa");
        Files.createDirectories(obb);
        Files.createDirectories(root.resolve("source"));
        Files.write(root.resolve("source/gtasa-v2.10.apk"), new byte[] {1, 2, 3});
        Files.write(obb.resolve(MAIN), new byte[] {4, 5, 6, 7});
        Files.write(obb.resolve(PATCH), new byte[] {8, 9, 10});
        String hash = "0".repeat(64);
        Files.writeString(root.resolve("READY"), "format=1\npackage=com.rockstargames.gtasa\nversion=2.10\n"
                + "apk.bytes=3\napk.sha256=" + hash + "\nmain.bytes=4\nmain.sha256=" + hash
                + "\nmain.entries=1\npatch.bytes=3\npatch.sha256=" + hash + "\npatch.entries=1\n",
                StandardCharsets.UTF_8);
        return root;
    }

    private static boolean rejectPointer(File filesDir, String value) throws Exception {
        writePointer(filesDir, value);
        return RuntimeDataArchivePaths.resolve(filesDir, RuntimeDataArchivePaths.DATA_PATCH).isEmpty();
    }

    private static void writePointer(File filesDir, String id) throws Exception {
        Path pointer = filesDir.toPath().resolve("game-data/active-generation");
        Files.createDirectories(pointer.getParent());
        Files.writeString(pointer, id, StandardCharsets.UTF_8);
    }

    private static void check(String name, boolean condition) {
        if (!condition) throw new AssertionError(name);
    }

    private static void deleteTree(Path path) throws Exception {
        if (!Files.exists(path)) return;
        try (var entries = Files.walk(path)) {
            entries.sorted((a, b) -> b.compareTo(a)).forEach(entry -> entry.toFile().delete());
        }
    }
}
