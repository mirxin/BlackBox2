package mirror.android.content;

import android.os.Build;

import mirror.RefClass;
import mirror.RefConstructor;
import mirror.RefInt;
import mirror.RefObject;

/**
 * Mirror class for android.content.AttributionSource
 * Added in Android 12 (API 31)
 */
public class AttributionSource {
    public static Class<?> TYPE;
    
    public static RefInt mAttributionSourceState$uid;
    public static RefObject<String> mAttributionSourceState$packageName;
    public static RefObject<Object> mAttributionSourceState$next;
    
    public static RefConstructor<Object> ctor;
    
    static {
        if (Build.VERSION.SDK_INT >= 31) {
            TYPE = RefClass.load(AttributionSource.class, "android.content.AttributionSource");
        }
    }
}
