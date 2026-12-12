package com.nvidia.devtech;

import android.app.Activity;

import java.io.File;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/** Application-local values queried by the engine's Android OS wrapper. */
public final class NvUtil {
    private static final NvUtil INSTANCE = new NvUtil();
    private final Map<String, String> values = new ConcurrentHashMap<>();
    private volatile Activity activity;

    private NvUtil() { }
    public static NvUtil getInstance() { return INSTANCE; }
    public void setActivity(Activity value) {
        activity = value;
        if (value != null) {
            File root = new File(value.getFilesDir(), "game-data");
            values.put("STORAGE_ROOT", root.getAbsolutePath() + File.separator);
            values.put("STORAGE_ROOT_BASE", root.getAbsolutePath());
        }
    }
    public boolean hasAppLocalValue(String key) { return values.containsKey(key); }
    public String getAppLocalValue(String key) { return values.get(key); }
    public void setAppLocalValue(String key, String value) {
        if (key != null && value != null) values.put(key, value);
    }
    public String getParameter(String name) {
        Activity current = activity;
        return current == null || name == null ? null : current.getIntent().getStringExtra(name);
    }
}
