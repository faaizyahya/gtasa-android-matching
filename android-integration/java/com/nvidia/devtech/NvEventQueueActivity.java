package com.nvidia.devtech;

import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Bundle;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.WindowManager;

import com.wardrumstudios.utils.WarMedia;
import com.wardrumstudios.utils.WarGamepad;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

import javax.microedition.khronos.egl.EGL10;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.egl.EGLContext;
import javax.microedition.khronos.egl.EGLDisplay;
import javax.microedition.khronos.egl.EGLSurface;

import host.runtimebridge.InputFrame;
import host.runtimebridge.RuntimeSession;

/**
 * IndoRoleplay compatibility host for the engine's existing NvEventQueueActivity JNI contract.
 * It owns no game state. Native calls are made by the serialized RuntimeAdapter worker or by the
 * engine's own event thread; Surface callbacks only publish/retire identities.
 */
public abstract class NvEventQueueActivity extends WarMedia {
    public interface FirstFrameListener {
        void onFirstFrame(long sessionId, long generation, long timestampNanos);
        void onRuntimeEndedBeforeFirstFrame(long sessionId, long generation, long timestampNanos);
    }

    public static class RawData {
        public byte[] data;
        public int length;
    }
    public static final class RawTexture extends RawData {
        public int width;
        public int height;
    }

    private static final class SurfaceEpoch {
        final Surface surface;
        private boolean retired;
        private int admittedUses;
        SurfaceEpoch(Surface surface) { this.surface = surface; }
        synchronized boolean beginUse() {
            if (retired) return false;
            admittedUses++;
            return true;
        }
        synchronized void endUse() {
            if (admittedUses <= 0) throw new IllegalStateException("Surface use count underflow");
            admittedUses--;
        }
        synchronized void retire() { retired = true; }
        synchronized boolean isRetired() { return retired; }
        synchronized boolean hasNoAdmittedUses() { return admittedUses == 0; }
    }

    private final Object eglLock = new Object();
    private final AtomicReference<SurfaceEpoch> currentEpoch = new AtomicReference<>();
    private final NativeEventThreadTermination nativeEventThreadTermination =
            new NativeEventThreadTermination();
    private final AtomicBoolean firstFrame = new AtomicBoolean();
    private volatile FirstFrameListener frameListener;
    private volatile long runtimeSessionId;
    private volatile long runtimeGeneration;
    private volatile boolean initReturned;
    private volatile boolean nativeLoopStopped;
    private volatile boolean nativeCleanupCompleted;
    private volatile boolean stopRequested;
    private EGL10 egl;
    private EGLDisplay eglDisplay;
    private EGLConfig eglConfig;
    private EGLContext eglContext;
    private EGLSurface eglSurface;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        NvUtil.getInstance().setActivity(this);
    }

    public boolean getSupportPauseResume() { return true; }

    public void bindRuntime(RuntimeSession session, FirstFrameListener listener) {
        if (initReturned || runtimeSessionId != 0) throw new IllegalStateException("legacy engine is one-shot");
        runtimeSessionId = session.sessionId();
        runtimeGeneration = session.generation();
        frameListener = listener;
        firstFrame.set(false);
    }

    public void attachRuntimeSurface(RuntimeSession session, Surface surface) {
        requireSession(session);
        if (surface == null || !surface.isValid() || surface != surfaceForRuntime()
                || surfaceWidthForRuntime() <= 0 || surfaceHeightForRuntime() <= 0)
            throw new IllegalStateException("runtime Surface is not the Activity's current Surface");
        if (currentEpoch.get() != null) throw new IllegalStateException("native Surface already attached");
        currentEpoch.set(new SurfaceEpoch(surface));
    }

    public void cancelPreparedRuntime(RuntimeSession session) {
        if (runtimeSessionId != 0 && (runtimeSessionId != session.sessionId()
                || runtimeGeneration != session.generation()))
            throw new IllegalStateException("cannot cancel a different runtime session");
        if (initReturned) throw new IllegalStateException("cannot cancel after native initialization");
        SurfaceEpoch epoch = currentEpoch.getAndSet(null);
        if (epoch != null) epoch.retire();
        runtimeSessionId = 0;
        runtimeGeneration = 0;
        frameListener = null;
    }

    public void retireRuntimeSurface(RuntimeSession session) {
        requireSession(session);
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch != null) epoch.retire();
    }

    /** UI Surface callbacks only update atomics; they never wait for the render or cleanup thread. */
    public void retireCurrentSurface() {
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch != null) epoch.retire();
    }

    public boolean startNativeRuntime(RuntimeSession session) {
        requireSession(session);
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch == null || !epoch.beginUse()) return false;
        try {
            if (!epoch.surface.isValid() || currentEpoch.get() != epoch) return false;
            jniNvAPKInit(getAssets());
            boolean started = init(true);
            if (!started) return false;
            initReturned = true;
            setWindowSize(surfaceWidthForRuntime(), surfaceHeightForRuntime());
            return true;
        } finally { epoch.endUse(); }
    }

    public void stopNativeRuntime(RuntimeSession session) {
        requireSession(session);
        if (!initReturned) throw new IllegalStateException("native initialization did not complete safely");
        if (nativeLoopStopped) return;
        // Called on the RuntimeAdapter's serialized worker, never from a Surface callback.
        stopRequested = true;
        WarGamepad.publish(WarGamepad.State.disconnected());
        quitAndWait();
        // quitAndWait() skips pthread_join if the event loop has already set s_alreadyFinishing.
        // The legacy loop invokes finish() before returning; join its attached Java Thread peer
        // as a second termination fence before JNI globals, EGL, or the Surface lease are freed.
        nativeEventThreadTermination.awaitTermination();
        nativeLoopStopped = true;
    }

    public void releaseNativeRuntime(RuntimeSession session) {
        requireSession(session);
        if (!nativeLoopStopped) throw new IllegalStateException("native loop has not stopped");
        SurfaceEpoch ownedEpoch = currentEpoch.get();
        if (ownedEpoch != null && !ownedEpoch.hasNoAdmittedUses())
            throw new IllegalStateException("Surface operations remain admitted after native loop stop");
        // JNI event globals and queue are released only after quitAndWait returned.
        if (!nativeCleanupCompleted) {
            cleanup();
            nativeCleanupCompleted = true;
        }
        synchronized (eglLock) {
            if (egl != null && eglDisplay != null && eglDisplay != EGL10.EGL_NO_DISPLAY) {
                if (eglContext != null && eglContext != EGL10.EGL_NO_CONTEXT
                        && !egl.eglMakeCurrent(eglDisplay, EGL10.EGL_NO_SURFACE,
                                EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_CONTEXT))
                    throw new IllegalStateException("EGL context unbind failed");
                if (eglSurface != null && eglSurface != EGL10.EGL_NO_SURFACE) {
                    if (!egl.eglDestroySurface(eglDisplay, eglSurface))
                        throw new IllegalStateException("EGL window surface release failed");
                    eglSurface = null;
                }
                if (eglContext != null && eglContext != EGL10.EGL_NO_CONTEXT) {
                    if (!egl.eglDestroyContext(eglDisplay, eglContext))
                        throw new IllegalStateException("EGL context release failed");
                    eglContext = null;
                }
                if (!egl.eglTerminate(eglDisplay))
                    throw new IllegalStateException("EGL display release failed");
            }
            egl = null; eglDisplay = null; eglConfig = null; eglContext = null; eglSurface = null;
        }
        SurfaceEpoch epoch = currentEpoch.getAndSet(null);
        if (epoch != null) epoch.retire();
        frameListener = null;
    }

    public void submitRuntimeInput(RuntimeSession session, InputFrame frame) {
        requireSession(session);
        com.wardrumstudios.utils.WarGamepad.publish(new com.wardrumstudios.utils.WarGamepad.State(
                true, (float) frame.moveStrafe(), (float) -frame.moveForward(),
                (float) frame.lookYaw(), (float) frame.lookPitch()));
    }

    public boolean dispatchRuntimeTouch(MotionEvent event) {
        SurfaceEpoch epoch = currentEpoch.get();
        if (!initReturned || epoch == null || !epoch.beginUse()) return false;
        try {
            if (epoch.isRetired() || currentEpoch.get() != epoch) return false;
            int count = Math.min(2, event.getPointerCount());
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            for (int i = 0; i < count; i++) {
                if (i == 0) { x1 = (int) event.getX(i); y1 = (int) event.getY(i); }
                else { x2 = (int) event.getX(i); y2 = (int) event.getY(i); }
            }
            return multiTouchEvent(event.getAction(), count, x1, y1, x2, y2, event);
        } finally { epoch.endUse(); }
    }

    /** Called by the real engine thread through the legacy JNI method table. */
    public boolean InitEGLAndGLES2(int version) {
        SurfaceEpoch epoch = currentEpoch.get();
        if (version < 2 || epoch == null || !epoch.beginUse()) return false;
        try {
            synchronized (eglLock) {
                if (epoch.isRetired() || currentEpoch.get() != epoch || !epoch.surface.isValid()) return false;
                if (eglContext == null && !createEglContext()) return false;
                if (eglSurface != null && eglSurface != EGL10.EGL_NO_SURFACE) {
                    if (!egl.eglDestroySurface(eglDisplay, eglSurface)) return false;
                    eglSurface = null;
                }
                eglSurface = egl.eglCreateWindowSurface(eglDisplay, eglConfig, epoch.surface, null);
                if (eglSurface == null || eglSurface == EGL10.EGL_NO_SURFACE
                        || egl.eglGetError() != EGL10.EGL_SUCCESS) return false;
                return egl.eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);
            }
        } finally { epoch.endUse(); }
    }

    private boolean createEglContext() {
        egl = (EGL10) EGLContext.getEGL();
        eglDisplay = egl.eglGetDisplay(EGL10.EGL_DEFAULT_DISPLAY);
        if (eglDisplay == null || eglDisplay == EGL10.EGL_NO_DISPLAY) return false;
        int[] version = new int[2];
        if (!egl.eglInitialize(eglDisplay, version)) return false;
        int[] attrs = {EGL10.EGL_RED_SIZE, 8, EGL10.EGL_GREEN_SIZE, 8, EGL10.EGL_BLUE_SIZE, 8,
                EGL10.EGL_ALPHA_SIZE, 8, EGL10.EGL_DEPTH_SIZE, 16, 0x3040, 4, EGL10.EGL_NONE};
        EGLConfig[] configs = new EGLConfig[1];
        int[] count = new int[1];
        if (!egl.eglChooseConfig(eglDisplay, attrs, configs, 1, count) || count[0] == 0) return false;
        eglConfig = configs[0];
        eglContext = egl.eglCreateContext(eglDisplay, eglConfig, EGL10.EGL_NO_CONTEXT,
                new int[] {0x3098, 2, EGL10.EGL_NONE});
        return eglContext != null && eglContext != EGL10.EGL_NO_CONTEXT;
    }

    public boolean swapBuffers() {
        FirstFrameListener listener = null;
        long sid = 0, generation = 0;
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch == null || !epoch.beginUse()) return false;
        try {
            boolean swapped;
            synchronized (eglLock) {
                if (epoch.isRetired() || currentEpoch.get() != epoch || egl == null || eglSurface == null
                        || eglSurface == EGL10.EGL_NO_SURFACE) return false;
                // The SurfaceRegistry lease and this epoch retain the Java Surface until the
                // engine loop is joined and EGL teardown is acknowledged.
                swapped = egl.eglSwapBuffers(eglDisplay, eglSurface);
                if (swapped && firstFrame.compareAndSet(false, true)) {
                    listener = frameListener;
                    sid = runtimeSessionId;
                    generation = runtimeGeneration;
                }
            }
            if (listener != null) listener.onFirstFrame(sid, generation, System.nanoTime());
            return swapped;
        } finally { epoch.endUse(); }
    }

    public boolean makeCurrent() {
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch == null || !epoch.beginUse()) return false;
        try {
            synchronized (eglLock) {
                return !epoch.isRetired() && currentEpoch.get() == epoch && egl != null
                        && eglSurface != null && eglContext != null
                        && egl.eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);
            }
        } finally { epoch.endUse(); }
    }
    public boolean unMakeCurrent() {
        SurfaceEpoch epoch = currentEpoch.get();
        if (epoch == null || !epoch.beginUse()) return false;
        try {
            synchronized (eglLock) {
                return egl != null && egl.eglMakeCurrent(eglDisplay, EGL10.EGL_NO_SURFACE,
                        EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_CONTEXT);
            }
        } finally { epoch.endUse(); }
    }

    @Override public void finish() {
        nativeEventThreadTermination.captureCurrentThread();
        if (!stopRequested && !firstFrame.get()) {
            FirstFrameListener listener = frameListener;
            if (listener != null) listener.onRuntimeEndedBeforeFirstFrame(runtimeSessionId,
                    runtimeGeneration, System.nanoTime());
        }
        if (Looper.myLooper() == Looper.getMainLooper()) super.finish();
        else runOnUiThread(super::finish);
    }

    public RawData loadFile(String name) {
        File file = safeGameDataFile(name);
        if (file != null && file.isFile()) {
            try (InputStream input = new java.io.FileInputStream(file)) { return readBounded(input); }
            catch (Exception ignored) { return null; }
        }
        try (InputStream input = getAssets().open(name)) { return readBounded(input); }
        catch (Exception ignored) { return null; }
    }

    public RawTexture loadTexture(String name) {
        RawData raw = loadFile(name);
        if (raw == null || raw.data == null) return null;
        Bitmap bitmap = BitmapFactory.decodeByteArray(raw.data, 0, raw.length);
        if (bitmap == null || bitmap.getWidth() > 8192 || bitmap.getHeight() > 8192) {
            if (bitmap != null) bitmap.recycle();
            return null;
        }
        try {
            int width = bitmap.getWidth(), height = bitmap.getHeight();
            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
            byte[] rgba = new byte[pixels.length * 4];
            int out = 0;
            for (int y = height - 1; y >= 0; y--) for (int x = 0; x < width; x++) {
                int argb = pixels[y * width + x];
                rgba[out++] = (byte) (argb >>> 16); rgba[out++] = (byte) (argb >>> 8);
                rgba[out++] = (byte) argb; rgba[out++] = (byte) (argb >>> 24);
            }
            RawTexture result = new RawTexture();
            result.width = width; result.height = height; result.data = rgba; result.length = rgba.length;
            return result;
        } finally { bitmap.recycle(); }
    }

    private RawData readBounded(InputStream input) throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        byte[] buffer = new byte[8192];
        int count, total = 0;
        while ((count = input.read(buffer)) != -1) {
            total += count;
            if (total > 64 * 1024 * 1024) return null;
            output.write(buffer, 0, count);
        }
        RawData result = new RawData(); result.data = output.toByteArray(); result.length = result.data.length;
        return result;
    }

    private File safeGameDataFile(String name) {
        if (name == null || name.isBlank()) return null;
        try {
            File root = new File(getFilesDir(), "game-data").getCanonicalFile();
            File file = new File(root, name).getCanonicalFile();
            return file.toPath().startsWith(root.toPath()) ? file : null;
        } catch (Exception invalid) { return null; }
    }

    public int getOrientation() { return getWindowManager().getDefaultDisplay().getRotation(); }

    private void requireSession(RuntimeSession session) {
        if (session == null || runtimeSessionId != session.sessionId() || runtimeGeneration != session.generation())
            throw new IllegalStateException("stale runtime session or generation");
    }

    protected abstract Surface surfaceForRuntime();
    protected abstract int surfaceWidthForRuntime();
    protected abstract int surfaceHeightForRuntime();

    public native boolean init(boolean initGraphics);
    public native boolean touchEvent(int action, int x, int y, MotionEvent event);
    public native boolean multiTouchEvent(int action, int count, int x1, int y1, int x2, int y2, MotionEvent event);
    public native boolean multiTouchEvent4(int action, int count, int x1, int y1, int x2, int y2,
                                           int x3, int y3, int x4, int y4, MotionEvent event);
    public native boolean keyEvent(int action, int keyCode, int unicodeChar, int metaState, KeyEvent event);
    public native boolean accelerometerEvent(float x, float y, float z);
    public native void cleanup();
    public native void setWindowSize(int width, int height);
    public native void quitAndWait();
    public native void resumeEvent();
    public native void pauseEvent();
    public native void imeClosed();
    public native void lowMemoryEvent();
    public native void jniNvAPKInit(AssetManager manager);
}
