package com.wardrumstudios.utils;

/** Optional billing surface required by the engine's Android JNI registration. */
public class WarBilling extends WarBase {
    public void AddSKU(String sku) { }
    public boolean InitBilling() { return false; }
    public boolean RequestPurchase(String sku) { return false; }
    public String LocalizedPrice(String sku) { return ""; }
    public void SetBillingKey(String key) { }
    public native void notifyChange(String sku, int eventId);
    public native void changeConnection(boolean connected);
}
