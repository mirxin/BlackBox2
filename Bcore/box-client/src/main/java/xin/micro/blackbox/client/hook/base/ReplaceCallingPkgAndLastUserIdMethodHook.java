package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.base.ReplaceCallingPkgAndLastUserIdMethodProxy}.
 *
 * <p>Rewrites the calling package and maps the virtual user id argument to the host user (0).
 * BlackBox's {@link MethodParameterUtils#replaceLastUserId(Object[])} targets <em>uid</em>
 * arguments, so this hook performs the user-id remap itself, only when the vapp really runs under a
 * non-zero user id.</p>
 */
public class ReplaceCallingPkgAndLastUserIdMethodHook extends StaticMethodHook {

    public ReplaceCallingPkgAndLastUserIdMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (args != null) {
            int userId = BClient.getUserId();
            if (userId != 0) {
                for (int i = args.length - 1; i >= 0; i--) {
                    if (args[i] instanceof Integer && (int) args[i] == userId) {
                        args[i] = 0;
                        break;
                    }
                }
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
        }
        return super.hook(who, method, args);
    }
}
