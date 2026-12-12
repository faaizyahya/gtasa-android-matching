package com.wardrumstudios.utils;

import android.view.ViewParent;

import java.util.concurrent.atomic.AtomicReference;

/** Bounded latest-value virtual controller read by the engine's existing Android gamepad poller. */
public class WarGamepad extends WarBilling {
    public record State(boolean active, float leftX, float leftY, float rightX, float rightY) {
        public static State disconnected() { return new State(false, 0, 0, 0, 0); }
    }

    private static final AtomicReference<State> STATE = new AtomicReference<>(State.disconnected());

    public static void publish(State state) { STATE.set(state == null ? State.disconnected() : state); }

    public int GetGamepadType(int index) {
        State state = STATE.get();
        return index == 0 && state.active() ? 5 /* OSGT_Generic */ : -1;
    }
    public int GetGamepadButtons(int index) { return 0; }
    public float GetGamepadAxis(int index, int axisId) {
        if (index != 0) return 0;
        State state = STATE.get();
        return switch (axisId) {
            case 0 -> state.leftX();
            case 1 -> state.leftY();
            case 2 -> state.rightX();
            case 3 -> state.rightY();
            default -> 0;
        };
    }
    public int GetGamepadTrack(int index, int trackId, int coordinate) { return 0; }
    public native boolean processTouchpadAsPointer(ViewParent parent, boolean enabled);
}
