package xin.micro.blackbox.client.hook;

import android.os.Parcel;

/** native binder 拦截的 Java 入口：binder_java.c 反射调用 onTransact；异常必须内部消化，返回 NOT_HANDLED 则原样转发。 */
public final class NativeBinderInterceptor {
    public static final int NOT_HANDLED = 0;

    public static final int HANDLED = 1;

    private NativeBinderInterceptor() {
    }

    // 签名须与 binder_java.c 缓存的 methodID 一致：(String,int,Parcel,Parcel,int)int。
    public static int onTransact(String descriptor, int code, Parcel data, Parcel reply,
                                 int argsOffset) {
        if (descriptor == null || data == null) {
            return NOT_HANDLED;
        }
        final NativeBinderRegistry.Interface target = NativeBinderRegistry.find(descriptor);
        if (target == null) {
            return NOT_HANDLED;
        }
        return target.dispatch(code, data, reply, argsOffset);
    }

}
