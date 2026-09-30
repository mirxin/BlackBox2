package mirror.android.content;

import android.os.IBinder;
import android.os.IInterface;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefStaticMethod;

public class IClipboard {
    public static Class<?> TYPE = RefClass.load(IClipboard.class, "android.content.IClipboard");

    public static class Stub {
        public static Class<?> TYPE = RefClass.load(Stub.class, "android.content.IClipboard$Stub");
        @MethodParams({IBinder.class})
        public static RefStaticMethod<IInterface> asInterface;
    }
}
