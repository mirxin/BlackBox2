package xin.micro.blackbox.client.hook.proxies.account;

import android.accounts.Account;
import android.accounts.IAccountManagerResponse;
import android.os.Bundle;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BAccountManager;

/**
 * Account manager ({@code IAccountManager})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code account/AccountManagerStub}. BlackBox had a complete
 * server-side account subsystem ({@code BAccountManagerService}, token cache, visibility) but it was
 * never wired: the service was not registered, there was no client wrapper and no proxy. This stub
 * routes the account operations to {@code BAccountManager}.</p>
 *
 * <p>This first slice covers the unambiguous account/token/user-data operations; the
 * callback-based session flows are added in a follow-up.</p>
 *
 * <p>旧实现里 {@code Account == null} 时走 {@code method.invoke(who, args)}（交给真实
 * IAccountManager）；native 拦截下「不认领」等价于原样转发，因此这些分支返回 null 且不声明
 * 认领即可。已处理的分支（含 void 方法）用 ThreadLocal 标记「本次已处理」，由
 * {@link #returnsNullResult()} 返回 true，避免 native 把原始事务再转发一遍。</p>
 */
public final class AccountManagerStub {
    private static final String TAG = "AccountManagerStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "android.accounts.IAccountManager";

    private AccountManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; account hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAuthenticatorTypes", new GetAuthenticatorTypes());
            hooks.put("getAccountsAsUser", new GetAccountsAsUser());
            hooks.put("getAccountsForPackage", new GetAccountsForPackage());
            hooks.put("getAccountsByTypeForPackage", new GetAccountsByTypeForPackage());
            hooks.put("addAccountExplicitly", new AddAccountExplicitly());
            hooks.put("removeAccountExplicitly", new RemoveAccountExplicitly());
            hooks.put("getPassword", new GetPassword());
            hooks.put("setPassword", new SetPassword());
            hooks.put("clearPassword", new ClearPassword());
            hooks.put("getUserData", new GetUserData());
            hooks.put("setUserData", new SetUserData());
            hooks.put("peekAuthToken", new PeekAuthToken());
            hooks.put("setAuthToken", new SetAuthToken());
            hooks.put("invalidateAuthToken", new InvalidateAuthToken());
            hooks.put("accountAuthenticated", new AccountAuthenticated());
            hooks.put("getAuthToken", new GetAuthToken());
            hooks.put("addAccount", new AddAccount());
            hooks.put("addAccountAsUser", new AddAccountAsUser());
            hooks.put("updateCredentials", new UpdateCredentials());
            hooks.put("editProperties", new EditProperties());
            hooks.put("confirmCredentialsAsUser", new ConfirmCredentialsAsUser());
            hooks.put("getAuthTokenLabel", new GetAuthTokenLabel());
            hooks.put("removeAccountAsUser", new RemoveAccountAsUser());
            hooks.put("getAccountByTypeAndFeatures", new GetAccountByTypeAndFeatures());
            hooks.put("getAccountsByFeatures", new GetAccountsByFeatures());
            hooks.put("copyAccountToUser", new CopyAccountToUser());
            hooks.put("updateAppPermission", new UpdateAppPermission());
            hooks.put("getPackagesAndVisibilityForAccount",
                    new GetPackagesAndVisibilityForAccount());
            hooks.put("addAccountExplicitlyWithVisibility",
                    new AddAccountExplicitlyWithVisibility());
            hooks.put("setAccountVisibility", new SetAccountVisibility());
            hooks.put("getAccountVisibility", new GetAccountVisibility());
            hooks.put("getAccountsAndVisibilityForPackage",
                    new GetAccountsAndVisibilityForPackage());
            hooks.put("registerAccountListener", new RegisterAccountListener());
            hooks.put("unregisterAccountListener", new UnregisterAccountListener());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register account hooks", t);
        }
    }

    // ---------------------------------------------------------------- 静态辅助

    static Account firstAccount(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof Account) {
                    return (Account) arg;
                }
            }
        }
        return null;
    }

    static String firstString(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof String) {
                    return (String) arg;
                }
            }
        }
        return null;
    }

    static String secondString(Object[] args) {
        if (args != null) {
            int seen = 0;
            for (Object arg : args) {
                if (arg instanceof String) {
                    seen++;
                    if (seen == 2) {
                        return (String) arg;
                    }
                }
            }
        }
        return null;
    }

    static IAccountManagerResponse firstResponse(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof IAccountManagerResponse) {
                    return (IAccountManagerResponse) arg;
                }
            }
        }
        return null;
    }

    static String[] firstStringArray(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof String[]) {
                    return (String[]) arg;
                }
            }
        }
        return null;
    }

    static Bundle firstBundle(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof Bundle) {
                    return (Bundle) arg;
                }
            }
        }
        return null;
    }

    static Map firstMap(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof Map) {
                    return (Map) arg;
                }
            }
        }
        return null;
    }

    static boolean nthBoolean(Object[] args, int n) {
        if (args != null) {
            int seen = 0;
            for (Object arg : args) {
                if (arg instanceof Boolean) {
                    if (seen == n) {
                        return (Boolean) arg;
                    }
                    seen++;
                }
            }
        }
        return false;
    }

    static int firstInteger(Object[] args) {
        if (args != null) {
            for (Object arg : args) {
                if (arg instanceof Integer) {
                    return (int) arg;
                }
            }
        }
        return 0;
    }

    static int secondInteger(Object[] args) {
        if (args != null) {
            int seen = 0;
            for (Object arg : args) {
                if (arg instanceof Integer) {
                    seen++;
                    if (seen == 2) {
                        return (int) arg;
                    }
                }
            }
        }
        return 0;
    }

    // ---------------------------------------------------------------- 通用 hook 基类

    /**
     * 账号接口 hook 基类。
     *
     * <p>{@link #claim(Object)}：本次已本地处理（含 void / 答案就是 null 的情况），
     * {@code returnsNullResult()} 返回 true 让 dispatch 认领；{@link #forward()}：不处理，
     * 返回 null 让 native 原样转发（等价旧代码的 {@code method.invoke(who, args)}）。</p>
     */
    abstract static class AccountHook extends BinderMethodHook {
        private final ThreadLocal<Boolean> claimed = new ThreadLocal<>();

        final Object claim(Object result) {
            if (result == null) {
                claimed.set(Boolean.TRUE);
            } else {
                // 有实际返回值时 dispatch 不会问 returnsNullResult()，别把标记留在
                // ThreadLocal 里（binder 线程池是复用的）。
                claimed.remove();
            }
            return result;
        }

        final Object forward() {
            claimed.remove();
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = claimed.get();
            claimed.remove();
            return Boolean.TRUE.equals(hit);
        }
    }

    static class GetAuthenticatorTypes extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return claim(BAccountManager.get().getAuthenticatorTypes());
        }
    }

    static class GetAccountsAsUser extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String type = firstString(args);
            if (type == null) {
                type = "";
            }
            return claim(BAccountManager.get().getAccountsAsUser(type));
        }
    }

    static class GetAccountsForPackage extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg = firstString(args);
            int uid = 0;
            if (args != null) {
                for (Object arg : args) {
                    if (arg instanceof Integer) {
                        uid = (int) arg;
                        break;
                    }
                }
            }
            return claim(BAccountManager.get().getAccountsForPackage(pkg, uid));
        }
    }

    static class GetAccountsByTypeForPackage extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String type = firstString(args);
            String pkg = secondString(args);
            return claim(BAccountManager.get().getAccountsByTypeForPackage(type, pkg));
        }
    }

    static class AddAccountExplicitly extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            return claim(BAccountManager.get().addAccountExplicitly(account, firstString(args), null));
        }
    }

    static class RemoveAccountExplicitly extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            return claim(BAccountManager.get().removeAccountExplicitly(account));
        }
    }

    static class GetPassword extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                // 旧代码是 `account == null ? null : ...`：直接返回 null，不转发。
                return claim(null);
            }
            return claim(BAccountManager.get().getPassword(account));
        }
    }

    static class SetPassword extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().setPassword(account, firstString(args));
            return claim(null);
        }
    }

    static class ClearPassword extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().clearPassword(account);
            return claim(null);
        }
    }

    static class GetUserData extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(null);
            }
            return claim(BAccountManager.get().getUserData(account, firstString(args)));
        }
    }

    static class SetUserData extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().setUserData(account, firstString(args), secondString(args));
            return claim(null);
        }
    }

    static class PeekAuthToken extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(null);
            }
            return claim(BAccountManager.get().peekAuthToken(account, firstString(args)));
        }
    }

    static class SetAuthToken extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().setAuthToken(account, firstString(args), secondString(args));
            return claim(null);
        }
    }

    static class InvalidateAuthToken extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().invalidateAuthToken(firstString(args), secondString(args));
            return claim(null);
        }
    }

    static class AccountAuthenticated extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(Boolean.FALSE);
            }
            return claim(BAccountManager.get().accountAuthenticated(account));
        }
    }

    static class GetAuthToken extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            IAccountManagerResponse response = firstResponse(args);
            Account account = firstAccount(args);
            if (response == null || account == null) {
                return forward();
            }
            BAccountManager.get().getAuthToken(response, account, firstString(args),
                    nthBoolean(args, 0), nthBoolean(args, 1), firstBundle(args));
            return claim(null);
        }
    }

    static class AddAccount extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().addAccount(firstResponse(args), firstString(args),
                    secondString(args), firstStringArray(args), nthBoolean(args, 0),
                    firstBundle(args));
            return claim(null);
        }
    }

    static class AddAccountAsUser extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().addAccountAsUser(firstResponse(args), firstString(args),
                    secondString(args), firstStringArray(args), nthBoolean(args, 0),
                    firstBundle(args));
            return claim(null);
        }
    }

    static class UpdateCredentials extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().updateCredentials(firstResponse(args), account, firstString(args),
                    nthBoolean(args, 0), firstBundle(args));
            return claim(null);
        }
    }

    static class EditProperties extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().editProperties(firstResponse(args), firstString(args),
                    nthBoolean(args, 0));
            return claim(null);
        }
    }

    static class ConfirmCredentialsAsUser extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().confirmCredentialsAsUser(firstResponse(args), account,
                    firstBundle(args), nthBoolean(args, 0));
            return claim(null);
        }
    }

    static class GetAuthTokenLabel extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().getAuthTokenLabel(firstResponse(args), firstString(args),
                    secondString(args));
            return claim(null);
        }
    }

    static class RemoveAccountAsUser extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().removeAccountAsUser(firstResponse(args), account,
                    nthBoolean(args, 0));
            return claim(null);
        }
    }

    static class GetAccountByTypeAndFeatures extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().getAccountByTypeAndFeatures(firstResponse(args), firstString(args),
                    firstStringArray(args));
            return claim(null);
        }
    }

    static class GetAccountsByFeatures extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().getAccountsByFeatures(firstResponse(args), firstString(args),
                    firstStringArray(args));
            return claim(null);
        }
    }

    static class CopyAccountToUser extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().copyAccountToUser(firstResponse(args), account,
                    firstInteger(args), secondInteger(args));
            return claim(null);
        }
    }

    static class UpdateAppPermission extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return forward();
            }
            BAccountManager.get().updateAppPermission(account, firstString(args),
                    firstInteger(args), nthBoolean(args, 0));
            return claim(null);
        }
    }

    static class GetPackagesAndVisibilityForAccount extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(null);
            }
            return claim(BAccountManager.get().getPackagesAndVisibilityForAccount(account));
        }
    }

    static class AddAccountExplicitlyWithVisibility extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(Boolean.FALSE);
            }
            return claim(BAccountManager.get().addAccountExplicitlyWithVisibility(account,
                    firstString(args), firstBundle(args), firstMap(args)));
        }
    }

    static class SetAccountVisibility extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(Boolean.FALSE);
            }
            return claim(BAccountManager.get().setAccountVisibility(account, firstString(args),
                    firstInteger(args)));
        }
    }

    static class GetAccountVisibility extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Account account = firstAccount(args);
            if (account == null) {
                return claim(0);
            }
            return claim(BAccountManager.get().getAccountVisibility(account, firstString(args)));
        }
    }

    static class GetAccountsAndVisibilityForPackage extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return claim(BAccountManager.get().getAccountsAndVisibilityForPackage(
                    firstString(args), secondString(args)));
        }
    }

    static class RegisterAccountListener extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().registerAccountListener(firstStringArray(args),
                    firstString(args));
            return claim(null);
        }
    }

    static class UnregisterAccountListener extends AccountHook {
        @Override
        protected Object beforeHook(Object[] args) {
            BAccountManager.get().unregisterAccountListener(firstStringArray(args),
                    firstString(args));
            return claim(null);
        }
    }
}
