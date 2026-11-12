package xin.micro.blackbox.client.hook.base;

import android.os.Process;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.server.user.BUserHandle;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceUidMethodProxy}.
 *
 * <p>If the uid at the given argument index belongs to the virtual app it is rewritten to the real
 * (host) uid before calling the original implementation.</p>
 */
public class ReplaceUidMethodHook extends StaticMethodHook {

    private final int mIndex;

    public ReplaceUidMethodHook(String name, int index) {
        super(name);
        this.mIndex = index;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (args != null && mIndex < args.length && args[mIndex] instanceof Integer) {
            int uid = (int) args[mIndex];
            if (uid == BClient.getVUid() || uid == BUserHandle.getAppId(Process.myUid())) {
                args[mIndex] = Process.myUid();
            }
        }
        return super.hook(who, method, args);
    }
}
