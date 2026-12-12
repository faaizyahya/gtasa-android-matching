package com.wardrumstudios.utils;

import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Debug;
import android.os.StatFs;
import android.os.Vibrator;
import android.util.DisplayMetrics;
import android.view.WindowManager;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.Locale;

/**
 * Minimal IndoRoleplay-owned implementation of the methods looked up by the legacy engine.
 * Optional billing, cloud, advertising, movie, and remote-service features stay unavailable.
 */
public class WarMedia extends WarGamepad {
    private File dataRoot() {
        File root = new File(getFilesDir(), "game-data");
        return root;
    }

    private File safeDataFile(String value) {
        if (value == null || value.isBlank()) return null;
        try {
            File root = dataRoot().getCanonicalFile();
            File file = new File(root, value).getCanonicalFile();
            return file.toPath().startsWith(root.toPath()) ? file : null;
        } catch (Exception invalid) { return null; }
    }

    public void ShowKeyboard(int type) { }
    public boolean IsKeyboardShown() { return false; }
    public void PlayMovie(String file, float volume) { }
    public void PlayMovieInFile(String file, float volume, int offset, int length) { }
    public void PlayMovieInWindow(String file, int x, int y, int width, int height,
                                  float volume, int offset, int length, int flags, boolean loop) { }
    public void StopMovie() { }
    public void MovieSetSkippable(boolean value) { }
    public int IsMoviePlaying() { return 0; }
    public boolean DeleteFile(String path) {
        File file = safeDataFile(path);
        return file != null && (!file.exists() || file.delete());
    }
    public boolean FileRename(String from, String to, int flags) {
        File source = safeDataFile(from), target = safeDataFile(to);
        if (source == null || target == null || !source.isFile()) return false;
        try {
            File parent = target.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) return false;
            Files.move(source.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
            return true;
        } catch (Exception failure) { return false; }
    }
    public int GetDeviceLocale() { return Locale.getDefault().toLanguageTag().hashCode(); }
    public int GetDeviceType() {
        long memoryMb = Math.max(256, Runtime.getRuntime().maxMemory() / (1024 * 1024));
        int processors = Runtime.getRuntime().availableProcessors() > 1 ? 1 : 0;
        return (int) Math.min(Integer.MAX_VALUE >>> 6, memoryMb) * 64 | (processors << 1);
    }
    public int GetDeviceInfo(int index) {
        return switch (index) {
            case 0 -> Build.VERSION.SDK_INT;
            case 1 -> Runtime.getRuntime().availableProcessors();
            default -> 0;
        };
    }
    public String GetAndroidBuildinfo(int index) {
        return switch (index) {
            case 0 -> Build.MANUFACTURER;
            case 1 -> Build.MODEL;
            case 2 -> Build.VERSION.RELEASE;
            default -> "";
        };
    }
    public String OBFU_GetDeviceID() { return ""; }
    public String FileGetArchiveName(int type) {
        return com.nvidia.devtech.RuntimeDataArchivePaths.resolve(getFilesDir(), type);
    }
    public boolean IsAppInstalled(String packageName) {
        if (packageName == null || !packageName.matches("[A-Za-z0-9_.]+")) return false;
        try { getPackageManager().getPackageInfo(packageName, 0); return true; }
        catch (Exception absent) { return false; }
    }
    public void OpenLink(String url) {
        if (url == null) return;
        Uri uri = Uri.parse(url);
        String scheme = uri.getScheme();
        if (!("https".equalsIgnoreCase(scheme) || "http".equalsIgnoreCase(scheme))) return;
        try { startActivity(new Intent(Intent.ACTION_VIEW, uri)); } catch (Exception ignored) { }
    }
    public void LoadAllGamesFromCloud() { }
    public String LoadGameFromCloud(int slot, byte[] buffer) { return ""; }
    public void SaveGameToCloud(int slot, byte[] buffer, int size) { }
    public boolean IsCloudAvailable() { return false; }
    public boolean NewCloudSaveAvailable(int slot) { return false; }
    public void MovieKeepAspectRatio(boolean value) { }
    public void MovieSetText(String text, boolean show, boolean subtitle) { }
    public void MovieDisplayText(boolean show) { }
    public void MovieClearText(boolean subtitle) { }
    public void MovieSetTextScale(int scale) { }
    public int GetSpecialBuildType() { return 0; }
    public void SendStatEvent(String id, boolean timed) { }
    public void SendStatEvent(String id, String name, String value, boolean timed) { }
    public void SendTimedStatEventEnd(String id) { }
    public int GetTotalMemory() { return (int) Math.min(Integer.MAX_VALUE, Runtime.getRuntime().maxMemory()); }
    public int GetLowThreshhold() { return 0; }
    public int GetAvailableMemory() { return (int) Math.min(Integer.MAX_VALUE, Runtime.getRuntime().freeMemory()); }
    public float GetScreenWidthInches() {
        DisplayMetrics metrics = getResources().getDisplayMetrics();
        return metrics.widthPixels / Math.max(1f, metrics.xdpi);
    }
    public String GetAppId() { return getPackageName(); }
    public void ScreenSetWakeLock(boolean enabled) {
        if (enabled) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
    public boolean ServiceAppCommand(String command, String args) { return false; }
    public int ServiceAppCommandValue(String command, String args) { return 0; }
    public boolean ServiceAppCommandInt(String command, int value) { return false; }
    public boolean isNetworkAvailable() { return false; }
    public boolean isWiFiAvailable() { return false; }
    public boolean isTV() { return false; }
    public void CreateTextBox(int id, int x, int y, int width, int height) { }
    public boolean ConvertToBitmap(byte[] bytes, int length) { return false; }
    public void VibratePhone(int milliseconds) {
        Vibrator vibrator = (Vibrator) getSystemService(VIBRATOR_SERVICE);
        if (vibrator != null && vibrator.hasVibrator() && milliseconds > 0 && milliseconds < 5000)
            vibrator.vibrate(milliseconds);
    }
    public void VibratePhoneEffect(int effect) { }
}
