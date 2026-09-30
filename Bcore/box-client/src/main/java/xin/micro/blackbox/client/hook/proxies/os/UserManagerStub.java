package xin.micro.blackbox.client.hook.proxies.os;

import android.content.Context;

import java.util.Collections;

import mirror.android.content.pm.UserInfo;
import mirror.android.os.IUserManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.user.UserManagerStub}.
 *
 * <p>Hides real user profiles/restrictions from vapps and rewrites package-scoped user queries.
 * The single-user model mirrors VirtualBox.</p>
 */
public class UserManagerStub extends BinderInvocationStub {

    public UserManagerStub() {
        super(ServiceManager.getService.call(Context.USER_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IUserManager.Stub.asInterface.call(ServiceManager.getService.call(Context.USER_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.USER_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("setApplicationRestrictions"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getApplicationRestrictions"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getApplicationRestrictionsForUser"));
        addMethodHook(new ResultStaticMethodHook("getProfileParent", null));
        addMethodHook(new ResultStaticMethodHook("getUserIcon", null));
        addMethodHook(new ResultStaticMethodHook("getUserInfo",
                UserInfo.ctor.newInstance(0, "Admin", UserInfo.FLAG_PRIMARY.get())));
        addMethodHook(new ResultStaticMethodHook("getDefaultGuestRestrictions", null));
        addMethodHook(new ResultStaticMethodHook("setDefaultGuestRestrictions", null));
        addMethodHook(new ResultStaticMethodHook("removeRestrictions", null));
        addMethodHook(new ResultStaticMethodHook("getUsers",
                Collections.singletonList(UserInfo.ctor.newInstance(0, "Admin", UserInfo.FLAG_PRIMARY.get()))));
        addMethodHook(new ResultStaticMethodHook("createUser", null));
        addMethodHook(new ResultStaticMethodHook("createProfileForUser", null));
        addMethodHook(new ResultStaticMethodHook("getProfiles", Collections.emptyList()));
    }
}
