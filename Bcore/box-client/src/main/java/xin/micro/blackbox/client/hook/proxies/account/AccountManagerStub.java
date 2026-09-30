package xin.micro.blackbox.client.hook.proxies.account;

import android.accounts.Account;
import android.accounts.IAccountManagerResponse;
import android.content.Context;
import android.os.Bundle;

import java.lang.reflect.Method;
import java.util.Map;

import mirror.android.accounts.IAccountManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.managers.BAccountManager;

/**
 * Account manager ({@code IAccountManager}).
 *
 * <p>Ported from VirtualBox {@code account/AccountManagerStub}. BlackBox had a complete
 * server-side account subsystem ({@code BAccountManagerService}, token cache, visibility) but it was
 * never wired: the service was not registered, there was no client wrapper and no proxy. This stub
 * routes the account operations to {@code BAccountManager}.</p>
 *
 * <p>This first slice covers the unambiguous account/token/user-data operations; the
 * callback-based session flows are added in a follow-up.</p>
 */
public class AccountManagerStub extends BinderInvocationStub {

    public AccountManagerStub() {
        super(ServiceManager.getService.call(Context.ACCOUNT_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IAccountManager.Stub.asInterface.call(ServiceManager.getService.call(Context.ACCOUNT_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.ACCOUNT_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new GetAuthenticatorTypes());
        addMethodHook(new GetAccountsAsUser());
        addMethodHook(new GetAccountsForPackage());
        addMethodHook(new GetAccountsByTypeForPackage());
        addMethodHook(new AddAccountExplicitly());
        addMethodHook(new RemoveAccountExplicitly());
        addMethodHook(new GetPassword());
        addMethodHook(new SetPassword());
        addMethodHook(new ClearPassword());
        addMethodHook(new GetUserData());
        addMethodHook(new SetUserData());
        addMethodHook(new PeekAuthToken());
        addMethodHook(new SetAuthToken());
        addMethodHook(new InvalidateAuthToken());
        addMethodHook(new AccountAuthenticated());
        addMethodHook(new GetAuthToken());
        addMethodHook(new AddAccount());
        addMethodHook(new AddAccountAsUser());
        addMethodHook(new UpdateCredentials());
        addMethodHook(new EditProperties());
        addMethodHook(new ConfirmCredentialsAsUser());
        addMethodHook(new GetAuthTokenLabel());
        addMethodHook(new RemoveAccountAsUser());
        addMethodHook(new GetAccountByTypeAndFeatures());
        addMethodHook(new GetAccountsByFeatures());
        addMethodHook(new CopyAccountToUser());
        addMethodHook(new UpdateAppPermission());
        addMethodHook(new GetPackagesAndVisibilityForAccount());
        addMethodHook(new AddAccountExplicitlyWithVisibility());
        addMethodHook(new SetAccountVisibility());
        addMethodHook(new GetAccountVisibility());
        addMethodHook(new GetAccountsAndVisibilityForPackage());
        addMethodHook(new RegisterAccountListener());
        addMethodHook(new UnregisterAccountListener());
    }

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

    static class GetAuthenticatorTypes extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAuthenticatorTypes";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return BAccountManager.get().getAuthenticatorTypes();
        }
    }

    static class GetAccountsAsUser extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountsAsUser";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String type = firstString(args);
            if (type == null) {
                type = "";
            }
            return BAccountManager.get().getAccountsAsUser(type);
        }
    }

    static class GetAccountsForPackage extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountsForPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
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
            return BAccountManager.get().getAccountsForPackage(pkg, uid);
        }
    }

    static class GetAccountsByTypeForPackage extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountsByTypeForPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String type = firstString(args);
            String pkg = secondString(args);
            return BAccountManager.get().getAccountsByTypeForPackage(type, pkg);
        }
    }

    static class AddAccountExplicitly extends MethodHook {
        @Override
        protected String getMethodName() {
            return "addAccountExplicitly";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            return BAccountManager.get().addAccountExplicitly(account, firstString(args), null);
        }
    }

    static class RemoveAccountExplicitly extends MethodHook {
        @Override
        protected String getMethodName() {
            return "removeAccountExplicitly";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            return BAccountManager.get().removeAccountExplicitly(account);
        }
    }

    static class GetPassword extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getPassword";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            return account == null ? null : BAccountManager.get().getPassword(account);
        }
    }

    static class SetPassword extends MethodHook {
        @Override
        protected String getMethodName() {
            return "setPassword";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().setPassword(account, firstString(args));
            return null;
        }
    }

    static class ClearPassword extends MethodHook {
        @Override
        protected String getMethodName() {
            return "clearPassword";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().clearPassword(account);
            return null;
        }
    }

    static class GetUserData extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getUserData";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            return account == null ? null : BAccountManager.get().getUserData(account, firstString(args));
        }
    }

    static class SetUserData extends MethodHook {
        @Override
        protected String getMethodName() {
            return "setUserData";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().setUserData(account, firstString(args), secondString(args));
            return null;
        }
    }

    static class PeekAuthToken extends MethodHook {
        @Override
        protected String getMethodName() {
            return "peekAuthToken";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            return account == null ? null : BAccountManager.get().peekAuthToken(account, firstString(args));
        }
    }

    static class SetAuthToken extends MethodHook {
        @Override
        protected String getMethodName() {
            return "setAuthToken";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().setAuthToken(account, firstString(args), secondString(args));
            return null;
        }
    }

    static class InvalidateAuthToken extends MethodHook {
        @Override
        protected String getMethodName() {
            return "invalidateAuthToken";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().invalidateAuthToken(firstString(args), secondString(args));
            return null;
        }
    }

    static class AccountAuthenticated extends MethodHook {
        @Override
        protected String getMethodName() {
            return "accountAuthenticated";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return false;
            }
            return BAccountManager.get().accountAuthenticated(account);
        }
    }

    static class GetAuthToken extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAuthToken";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            IAccountManagerResponse response = firstResponse(args);
            Account account = firstAccount(args);
            if (response == null || account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().getAuthToken(response, account, firstString(args),
                    nthBoolean(args, 0), nthBoolean(args, 1), firstBundle(args));
            return null;
        }
    }

    static class AddAccount extends MethodHook {
        @Override
        protected String getMethodName() {
            return "addAccount";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().addAccount(firstResponse(args), firstString(args), secondString(args),
                    firstStringArray(args), nthBoolean(args, 0), firstBundle(args));
            return null;
        }
    }

    static class AddAccountAsUser extends AddAccount {
        @Override
        protected String getMethodName() {
            return "addAccountAsUser";
        }
    }

    static class UpdateCredentials extends MethodHook {
        @Override
        protected String getMethodName() {
            return "updateCredentials";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().updateCredentials(firstResponse(args), account, firstString(args),
                    nthBoolean(args, 0), firstBundle(args));
            return null;
        }
    }

    static class EditProperties extends MethodHook {
        @Override
        protected String getMethodName() {
            return "editProperties";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().editProperties(firstResponse(args), firstString(args),
                    nthBoolean(args, 0));
            return null;
        }
    }

    static class ConfirmCredentialsAsUser extends MethodHook {
        @Override
        protected String getMethodName() {
            return "confirmCredentialsAsUser";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().confirmCredentialsAsUser(firstResponse(args), account,
                    firstBundle(args), nthBoolean(args, 0));
            return null;
        }
    }

    static class GetAuthTokenLabel extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAuthTokenLabel";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().getAuthTokenLabel(firstResponse(args), firstString(args),
                    secondString(args));
            return null;
        }
    }

    static class RemoveAccountAsUser extends MethodHook {
        @Override
        protected String getMethodName() {
            return "removeAccountAsUser";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().removeAccountAsUser(firstResponse(args), account,
                    nthBoolean(args, 0));
            return null;
        }
    }

    static class GetAccountByTypeAndFeatures extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountByTypeAndFeatures";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().getAccountByTypeAndFeatures(firstResponse(args), firstString(args),
                    firstStringArray(args));
            return null;
        }
    }

    static class GetAccountsByFeatures extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountsByFeatures";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().getAccountsByFeatures(firstResponse(args), firstString(args),
                    firstStringArray(args));
            return null;
        }
    }

    static class CopyAccountToUser extends MethodHook {
        @Override
        protected String getMethodName() {
            return "copyAccountToUser";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().copyAccountToUser(firstResponse(args), account,
                    firstInteger(args), secondInteger(args));
            return null;
        }
    }

    static class UpdateAppPermission extends MethodHook {
        @Override
        protected String getMethodName() {
            return "updateAppPermission";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return method.invoke(who, args);
            }
            BAccountManager.get().updateAppPermission(account, firstString(args),
                    firstInteger(args), nthBoolean(args, 0));
            return null;
        }
    }

    static class GetPackagesAndVisibilityForAccount extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getPackagesAndVisibilityForAccount";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            return account == null ? null : BAccountManager.get().getPackagesAndVisibilityForAccount(account);
        }
    }

    static class AddAccountExplicitlyWithVisibility extends MethodHook {
        @Override
        protected String getMethodName() {
            return "addAccountExplicitlyWithVisibility";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return false;
            }
            return BAccountManager.get().addAccountExplicitlyWithVisibility(account, firstString(args),
                    firstBundle(args), firstMap(args));
        }
    }

    static class SetAccountVisibility extends MethodHook {
        @Override
        protected String getMethodName() {
            return "setAccountVisibility";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            if (account == null) {
                return false;
            }
            return BAccountManager.get().setAccountVisibility(account, firstString(args),
                    firstInteger(args));
        }
    }

    static class GetAccountVisibility extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountVisibility";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Account account = firstAccount(args);
            return account == null ? 0
                    : BAccountManager.get().getAccountVisibility(account, firstString(args));
        }
    }

    static class GetAccountsAndVisibilityForPackage extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getAccountsAndVisibilityForPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return BAccountManager.get().getAccountsAndVisibilityForPackage(firstString(args),
                    secondString(args));
        }
    }

    static class RegisterAccountListener extends MethodHook {
        @Override
        protected String getMethodName() {
            return "registerAccountListener";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().registerAccountListener(firstStringArray(args), firstString(args));
            return null;
        }
    }

    static class UnregisterAccountListener extends MethodHook {
        @Override
        protected String getMethodName() {
            return "unregisterAccountListener";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BAccountManager.get().unregisterAccountListener(firstStringArray(args), firstString(args));
            return null;
        }
    }
}
