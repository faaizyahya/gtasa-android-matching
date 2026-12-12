package com.nvidia.devtech;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Fail-closed termination fence for the legacy JNI event thread. The native helper names that
 * attached Java thread "NVEvent" before entering the loop and calls the Activity's finish()
 * method immediately before the native thread returns.
 */
final class NativeEventThreadTermination {
    private static final String EVENT_THREAD_NAME = "NVEvent";

    private final AtomicReference<Thread> eventThread = new AtomicReference<>();
    private final CountDownLatch eventThreadCaptured = new CountDownLatch(1);

    void captureCurrentThread() {
        Thread current = Thread.currentThread();
        if (!EVENT_THREAD_NAME.equals(current.getName())) return;
        Thread previous = eventThread.get();
        if (previous == null) {
            if (!eventThread.compareAndSet(null, current)) previous = eventThread.get();
        }
        if (previous != null && previous != current)
            throw new IllegalStateException("multiple native event threads observed");
        eventThreadCaptured.countDown();
    }

    /** Waits off the UI thread; interruptions are remembered and restored after native exit. */
    void awaitTermination() {
        if (Thread.currentThread().getName().equals(EVENT_THREAD_NAME))
            throw new IllegalStateException("native event thread cannot join itself");

        boolean interrupted = false;
        try {
            while (true) {
                try {
                    eventThreadCaptured.await();
                    break;
                } catch (InterruptedException ignored) {
                    interrupted = true;
                }
            }

            Thread owner = eventThread.get();
            if (owner == null) throw new IllegalStateException("native event thread identity missing");
            while (true) {
                try {
                    owner.join();
                    break;
                } catch (InterruptedException ignored) {
                    interrupted = true;
                }
            }
        } finally {
            if (interrupted) Thread.currentThread().interrupt();
        }
    }
}
