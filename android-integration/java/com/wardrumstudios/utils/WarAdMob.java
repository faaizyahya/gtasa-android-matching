package com.wardrumstudios.utils;

/** Advertising integration is deliberately unavailable in the IndoRoleplay runtime. */
public final class WarAdMob extends WarBase {
    public native void jniWarAdMob();
    public void ShowAdPopup() { }
    public int GetAdState(int resultType) { return 0; }
}
