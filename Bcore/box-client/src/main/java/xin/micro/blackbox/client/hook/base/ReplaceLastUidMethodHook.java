package xin.micro.blackbox.client.hook.base;

import android.os.Process;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.server.user.BUserHandle;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.ReplaceLastUidMethodProxy}.
 *
 * <p>Rewrites the last uid argument if it belongs to the virtual app.</p>
 */
public class ReplaceLastUidMethodHook extends StaticMethodHook {

    public ReplaceLastUidMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (args != null) {
            for (int i = args.length - 1; i >= 0; i--) {
                if (args[i] instanceof Integer) {
                    int uid = (int) args[i];
                    if (uid == BClient.getVUid() || uid == BUserHandle.getAppId(Process.myUid())) {
                        args[i] = Process.myUid();
                    }
                    break;
                }
            }
        }
        return super.hook(who, method, args);
    }
}
