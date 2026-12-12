package com.wardrumstudios.utils;

/** Notifications are intentionally inert until an IndoRoleplay notification service exists. */
public final class WarService extends WarBase {
    public native void jniWarService();
    public void LocalPushNotification(int seconds, String title, String message) { }
    public void LocalPushNotificationCancel() { }
}
