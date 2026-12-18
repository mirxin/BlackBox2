package xin.micro.blackbox.server.accounts;

import android.accounts.AbstractAccountAuthenticator;
import android.accounts.Account;
import android.accounts.AccountManager;
import android.accounts.AuthenticatorDescription;
import android.accounts.IAccountAuthenticator;
import android.accounts.IAccountAuthenticatorResponse;
import android.accounts.IAccountManagerResponse;
import android.annotation.SuppressLint;
import android.content.ClipData;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.content.res.XmlResourceParser;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Parcelable;
import android.os.RemoteException;
import android.os.SystemClock;
import android.text.TextUtils;
import android.util.AttributeSet;
import android.util.Log;
import android.util.Xml;

import androidx.annotation.NonNull;
import androidx.core.util.Preconditions;

import org.xmlpull.v1.XmlPullParser;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.LinkedList;
import java.util.List;
import java.util.Map;
import java.util.Objects;

import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ParcelFileUtils;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.pm.PackageMonitor;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.ArrayUtils;
import xin.micro.blackbox.utils.Slog;

/**
 * Created by BlackBox on 2022/3/3.
 */
@SuppressLint("InlinedApi")
public class BAccountManagerService extends IBAccountManagerService.Stub
        implements ISystemService, PackageMonitor {
    private static final String TAG = "AccountManagerService";

    private static final BAccountManagerService service = new BAccountManagerService();

    private static final Account[] EMPTY_ACCOUNT_ARRAY = new Account[]{};

    // Messages that can be sent on handler
    private static final int MESSAGE_TIMED_OUT = 3;
    private static final int MESSAGE_COPY_SHARED_ACCOUNT = 4;

    private final BPackageManagerService pms;
    private final Map<Integer, BUserAccounts> userAccountsMap = new HashMap<>();
    private final AuthenticatorCache authenticatorCache = new AuthenticatorCache();

    private final LinkedList<TokenCache> tokenCaches = new LinkedList<>();
    private final LinkedHashMap<String, Session> sessions = new LinkedHashMap<String, Session>();
    private final Handler handler = new Handler(Looper.getMainLooper());

    private final Context context;

    private BAccountManagerService() {
        context = ServiceCore.getInstance().getContext();
        pms = BPackageManagerService.get();
    }

    public static BAccountManagerService get() {
        return service;
    }

    private static boolean isVisibleForPackage(BAccount account, String packageName) {
        Integer visibility = account.visibility.get(packageName);
        return visibility != null && visibility == AccountManager.VISIBILITY_VISIBLE;
    }

    private static AuthenticatorDescription parseAuthenticatorDescription(
            Resources resources, String packageName, AttributeSet attributeSet) {
        TypedArray array =
                resources.obtainAttributes(attributeSet, mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator.get());
        try {
            String accountType = array.getString(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_accountType.get());
            int label = array.getResourceId(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_label.get(), 0);
            int icon = array.getResourceId(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_icon.get(), 0);
            int smallIcon = array.getResourceId(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_smallIcon.get(), 0);
            int accountPreferences =
                    array.getResourceId(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_accountPreferences.get(), 0);
            boolean customTokens =
                    array.getBoolean(mirror.com.android.internal.R_Hide.styleable.AccountAuthenticator_customTokens.get(), false);
            if (TextUtils.isEmpty(accountType)) {
                return null;
            }
            return new AuthenticatorDescription(
                    accountType, packageName, label, icon, smallIcon, accountPreferences, customTokens);
        } finally {
            array.recycle();
        }
    }

    @Override
    public void systemReady() {
        loadAccounts();
        loadAuthenticatorCache(null);
        pms.addPackageMonitor(this);
    }

    @Override
    public void onPackageUninstalled(String packageName, boolean isRemove, int userId) {
        loadAuthenticatorCache(null);
    }

    @Override
    public void onPackageInstalled(String packageName, int userId) {
        loadAuthenticatorCache(packageName);
    }

    private void loadAccounts() {
        // 走公共的 Parcel 文件读写（server/ParcelFileUtils），失败保持已有状态。
        ParcelFileUtils.read(
                getAccountsConfFile(),
                parcel -> {
                    HashMap<Integer, BUserAccounts> accountsMap =
                            parcel.readHashMap(BUserAccounts.class.getClassLoader());
                    if (accountsMap == null) {
                        return;
                    }
                    synchronized (userAccountsMap) {
                        userAccountsMap.clear();
                        userAccountsMap.putAll(accountsMap);
                    }
                });
    }

    private void saveAllAccounts() {
        synchronized (userAccountsMap) {
            ParcelFileUtils.writeAtomically(getAccountsConfFile(), parcel -> parcel.writeMap(userAccountsMap));
        }
    }

    @Override
    public String getPassword(Account account, int userId) {
        if (Log.isLoggable(TAG, Log.VERBOSE)) {
            Log.v(
                    TAG,
                    "getPassword: "
                            + account
                            + ", caller's uid "
                            + Binder.getCallingUid()
                            + ", pid "
                            + Binder.getCallingPid());
        }
        if (account == null) throw new IllegalArgumentException("account is null");
        BUserAccounts accounts = getUserAccounts(userId);
        return readPasswordInternal(accounts, account);
    }

    @Override
    public String getUserData(Account account, String key, int userId) {
        if (Log.isLoggable(TAG, Log.VERBOSE)) {
            String msg =
                    String.format(
                            "getUserData( account: %s, key: %s, callerUid: %s, pid: %s",
                            account, key, Binder.getCallingUid(), Binder.getCallingPid());
            Log.v(TAG, msg);
        }
        Objects.requireNonNull(account, "account cannot be null");
        Objects.requireNonNull(key, "key cannot be null");
        BUserAccounts accounts = getUserAccounts(userId);
        return readUserDataInternal(accounts, account, key);
    }

    /**
     * 在用户账号表上加锁遍历、按条件过滤并取值。{@code getAccountsForPackage} /
     * {@code getAccountsByTypeForPackage} / {@code getAccountsAsUser} 原先各自抄了一遍同样的
     * "加锁 → 遍历 → new ArrayList → toArray" 循环。
     */
    private <T> List<T> collectAccountValues(int userId, AccountPredicate predicate, AccountValue<T> value) {
        BUserAccounts userAccounts = getUserAccounts(userId);
        List<T> result = new ArrayList<>();
        synchronized (userAccounts.lock) {
            for (BAccount account : userAccounts.accounts) {
                if (predicate.accept(account)) {
                    result.add(value.get(account));
                }
            }
        }
        return result;
    }

    @Override
    public AuthenticatorDescription[] getAuthenticatorTypes(int userId) {
        // Only allow the system process to read accounts of other users
        return collectAccountValues(
                userId,
                account -> authenticatorCache.authenticators.get(account.account.type) != null,
                account -> authenticatorCache.authenticators.get(account.account.type).desc)
                .toArray(new AuthenticatorDescription[]{});
    }

    @Override
    public Account[] getAccountsForPackage(String packageName, int uid, int userId) {
        // Only allow the system process to read accounts of other users
        return collectAccountValues(
                userId,
                account -> isVisibleForPackage(account, packageName),
                account -> account.account)
                .toArray(new Account[]{});
    }

    @Override
    public Account[] getAccountsByTypeForPackage(String type, String packageName, int userId) {
        // Only allow the system process to read accounts of other users
        return collectAccountValues(
                userId,
                account -> account.account.type.equals(type) && isVisibleForPackage(account, packageName),
                account -> account.account)
                .toArray(new Account[]{});
    }

    @Override
    public Account[] getAccountsAsUser(String accountType, int userId) {
        return collectAccountValues(
                userId, account -> account.account.type.equals(accountType), account -> account.account)
                .toArray(new Account[]{});
    }

    @Override
    public void getAccountByTypeAndFeatures(
            IAccountManagerResponse response, String accountType, String[] features, int userId) {
        if (response == null) throw new IllegalArgumentException("response is null");
        if (accountType == null) throw new IllegalArgumentException("accountType is null");

        String opPackageName = getCallingPackageName();

        BUserAccounts userAccounts = getUserAccounts(userId);
        if (ArrayUtils.isEmpty(features)) {
            Account[] accountsWithManagedNotVisible =
                    getAccountsFromCache(
                            userAccounts, accountType, opPackageName, true /* include managed not visible */);
            handleGetAccountsResult(response, accountsWithManagedNotVisible, opPackageName, userId);
            return;
        }

        IAccountManagerResponse retrieveAccountsResponse =
                new IAccountManagerResponse.Stub() {
                    @Override
                    public void onResult(Bundle value) throws RemoteException {
                        Parcelable[] parcelables = value.getParcelableArray(AccountManager.KEY_ACCOUNTS);
                        Account[] accounts = new Account[parcelables.length];
                        for (int i = 0; i < parcelables.length; i++) {
                            accounts[i] = (Account) parcelables[i];
                        }
                        handleGetAccountsResult(response, accounts, opPackageName, userId);
                    }

                    @Override
                    public void onError(int errorCode, String errorMessage) throws RemoteException {
                        // Will not be called in this case.
                    }
                };
        new GetAccountsByTypeAndFeatureSession(
                userAccounts,
                retrieveAccountsResponse,
                accountType,
                features,
                userId,
                opPackageName,
                true /* include managed not visible */)
                .bind();
    }

    @Override
    public void getAccountsByFeatures(
            IAccountManagerResponse response, String type, String[] features, int userId) {
        if (response == null) throw new IllegalArgumentException("response is null");
        if (type == null) throw new IllegalArgumentException("accountType is null");

        String opPackageName = getCallingPackageName();
        // check visibleAccountTypes
        BUserAccounts userAccounts = getUserAccounts(userId);
        if (features == null || features.length == 0) {
            Account[] accounts = getAccountsFromCache(userAccounts, type, opPackageName, false);
            Bundle result = new Bundle();
            result.putParcelableArray(AccountManager.KEY_ACCOUNTS, accounts);
            onResult(response, result);
            return;
        }
        new GetAccountsByTypeAndFeatureSession(
                userAccounts,
                response,
                type,
                features,
                userId,
                opPackageName,
                false /* include managed not visible */)
                .bind();
    }

    @Override
    public boolean addAccountExplicitly(Account account, String password, Bundle extras, int userId) {
        return addAccountExplicitlyWithVisibility(account, password, extras, null, userId);
    }

    @Override
    public void removeAccountAsUser(
            IAccountManagerResponse response, Account account, boolean expectActivityLaunch, int userId) {
        Preconditions.checkArgument(account != null, "account cannot be null");
        Preconditions.checkArgument(response != null, "response cannot be null");
        // Only allow the system process to modify accounts of other users
        /*
         * Only the system, authenticator or profile owner should be allowed to remove accounts for
         * that authenticator.  This will let users remove accounts (via Settings in the system) but
         * not arbitrary applications (like competing authenticators).
         */
        BUserAccounts accounts = getUserAccounts(userId);
        new RemoveAccountSession(accounts, response, account, expectActivityLaunch).bind();
    }

    @Override
    public boolean removeAccountExplicitly(Account account, int userId) {
        final int callingUid = Binder.getCallingUid();
        if (Log.isLoggable(TAG, Log.VERBOSE)) {
            Log.v(
                    TAG,
                    "removeAccountExplicitly: "
                            + account
                            + ", caller's uid "
                            + callingUid
                            + ", pid "
                            + Binder.getCallingPid());
        }
        if (account == null) {
            /*
             * Null accounts should result in returning false, as per
             * AccountManage.addAccountExplicitly(...) java doc.
             */
            Log.e(TAG, "account is null");
            return false;
        }
        BUserAccounts accounts = getUserAccounts(userId);
        return removeAccountInternal(accounts, account);
    }

    @Override
    public void copyAccountToUser(
            IAccountManagerResponse response, Account account, int userFrom, int userTo) {
        final BUserAccounts fromAccounts = getUserAccounts(userFrom);
        final BUserAccounts toAccounts = getUserAccounts(userTo);
        if (fromAccounts == null || toAccounts == null) {
            if (response != null) {
                Bundle result = new Bundle();
                result.putBoolean(AccountManager.KEY_BOOLEAN_RESULT, false);
                try {
                    response.onResult(result);
                } catch (RemoteException e) {
                    Slog.w(TAG, "Failed to report error back to the client." + e);
                }
            }
            return;
        }

        Slog.d(
                TAG,
                "Copying account " + account.toString() + " from user " + userFrom + " to user " + userTo);
        new Session(
                fromAccounts,
                response,
                account.type,
                false,
                false /* stripAuthTokenFromResult */,
                account.name,
                false /* authDetailsRequired */) {
            @Override
            protected String toDebugString(long now) {
                return super.toDebugString(now) + ", getAccountCredentialsForClone" + ", " + account.type;
            }

            @Override
            public void run() throws RemoteException {
                authenticator.getAccountCredentialsForCloning(this, account);
            }

            @Override
            public void onResult(Bundle result) {
                if (result != null && result.getBoolean(AccountManager.KEY_BOOLEAN_RESULT, false)) {
                    // Create a Session for the target user and pass in the bundle
                    completeCloningAccount(response, result, account, toAccounts, userFrom);
                } else {
                    super.onResult(result);
                }
            }
        }.bind();
    }

    @Override
    public void invalidateAuthToken(String accountType, String authToken, int userId) {
        BUserAccounts accounts = getUserAccounts(userId);
        synchronized (accounts.lock) {
            boolean changed = false;
            for (BAccount account : accounts.accounts) {
                if (account.account.type.equals(accountType)) {
                    account.accountUserData.values().remove(authToken);
                    changed = true;
                }
            }
            if (changed) {
                saveAllAccounts();
            }
        }

        synchronized (tokenCaches) {
            Iterator<TokenCache> iterator = tokenCaches.iterator();
            while (iterator.hasNext()) {
                TokenCache next = iterator.next();
                if (next.account.type.equals(accountType)
                        && next.userId == userId
                        && next.authToken.equals(authToken)) {
                    iterator.remove();
                }
            }
        }
    }

    @Override
    public String peekAuthToken(Account account, String authTokenType, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        Objects.requireNonNull(authTokenType, "authTokenType cannot be null");
        BUserAccounts accounts = getUserAccounts(userId);
        if (accounts == null) return null;
        synchronized (accounts.lock) {
            return accounts.getAuthToken(account).get(authTokenType);
        }
    }

    @Override
    public void setAuthToken(Account account, String authTokenType, String authToken, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        Objects.requireNonNull(authTokenType, "authTokenType cannot be null");

        BUserAccounts accounts = getUserAccounts(userId);
        if (accounts == null) return;
        synchronized (accounts.lock) {
            accounts.getAuthToken(account).put(authTokenType, authToken);
            saveAllAccounts();
        }
    }

    @Override
    public void setPassword(Account account, String password, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        BUserAccounts accounts = getUserAccounts(userId);
        if (accounts == null) return;
        synchronized (accounts.lock) {
            BAccount bAccount = accounts.getAccount(account);
            bAccount.password = password;
            bAccount.authTokens.clear();
            saveAllAccounts();
        }
        synchronized (tokenCaches) {
            Iterator<TokenCache> iterator = tokenCaches.iterator();
            while (iterator.hasNext()) {
                TokenCache next = iterator.next();
                if (next.account.equals(account) && next.userId == userId) {
                    iterator.remove();
                }
            }
        }
    }

    @Override
    public void clearPassword(Account account, int userId) {
        setPassword(account, null, userId);
    }

    @Override
    public void setUserData(Account account, String key, String value, int userId) {
        if (key == null) throw new IllegalArgumentException("key is null");
        if (account == null) throw new IllegalArgumentException("account is null");

        BUserAccounts accounts = getUserAccounts(userId);
        if (accounts == null) return;
        synchronized (accounts.lock) {
            accounts.getAccountUserData(account).put(key, value);
            saveAllAccounts();
        }
    }

    @Override
    public void updateAppPermission(Account account, String authTokenType, int uid, boolean value) {
        // system
    }

    @Override
    public void getAuthToken(
            IAccountManagerResponse response,
            Account account,
            String authTokenType,
            boolean notifyOnAuthFailure,
            boolean expectActivityLaunch,
            Bundle loginOptions,
            int userId) {
        Preconditions.checkArgument(response != null, "response cannot be null");
        try {
            if (account == null) {
                Slog.w(TAG, "getAuthToken called with null account");
                response.onError(AccountManager.ERROR_CODE_BAD_ARGUMENTS, "account is null");
                return;
            }
            if (authTokenType == null) {
                Slog.w(TAG, "getAuthToken called with null authTokenType");
                response.onError(AccountManager.ERROR_CODE_BAD_ARGUMENTS, "authTokenType is null");
                return;
            }
        } catch (RemoteException e) {
            Slog.w(TAG, "Failed to report error back to the client." + e);
            return;
        }
        final BUserAccounts accounts = getUserAccounts(userId);
        AuthenticatorInfo authenticatorInfo = authenticatorCache.authenticators.get(account.type);

        final boolean customTokens = authenticatorInfo != null && authenticatorInfo.desc.customTokens;

        // Get the calling package. We will use it for the purpose of caching.
        final String callerPkg = loginOptions.getString(AccountManager.KEY_ANDROID_PACKAGE_NAME);

        // let authenticator know the identity of the caller
        loginOptions.putInt(AccountManager.KEY_CALLER_UID, Binder.getCallingUid());
        loginOptions.putInt(AccountManager.KEY_CALLER_PID, Binder.getCallingPid());

        if (notifyOnAuthFailure) {
            loginOptions.putBoolean("_KEY_NOTIFY_ON_FAILURE", true);
        }

        // if the caller has permission, do the peek. otherwise go the more expensive
        // route of starting a Session
        if (!customTokens) {
            String authToken = readAuthTokenInternal(accounts, account, authTokenType);
            if (authToken != null) {
                Bundle result = new Bundle();
                result.putString(AccountManager.KEY_AUTHTOKEN, authToken);
                result.putString(AccountManager.KEY_ACCOUNT_NAME, account.name);
                result.putString(AccountManager.KEY_ACCOUNT_TYPE, account.type);
                onResult(response, result);
                return;
            }
        }

        if (customTokens) {
            /*
             * Look up tokens in the new cache only if the loginOptions don't have parameters
             * outside of those expected to be injected by the AccountManager, e.g.
             * ANDORID_PACKAGE_NAME.
             */
            String token = readCachedTokenInternal(accounts, account, authTokenType, callerPkg);
            if (token != null) {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, "getAuthToken: cache hit ofr custom token authenticator.");
                }
                Bundle result = new Bundle();
                result.putString(AccountManager.KEY_AUTHTOKEN, token);
                result.putString(AccountManager.KEY_ACCOUNT_NAME, account.name);
                result.putString(AccountManager.KEY_ACCOUNT_TYPE, account.type);
                onResult(response, result);
                return;
            }
        }

        new Session(
                accounts,
                response,
                account.type,
                expectActivityLaunch,
                false /* stripAuthTokenFromResult */,
                account.name,
                false /* authDetailsRequired */) {
            @Override
            protected String toDebugString(long now) {
                if (loginOptions != null) loginOptions.keySet();
                return super.toDebugString(now)
                        + ", getAuthToken"
                        + ", "
                        + account
                        + ", authTokenType "
                        + authTokenType
                        + ", loginOptions "
                        + loginOptions
                        + ", notifyOnAuthFailure "
                        + notifyOnAuthFailure;
            }

            @Override
            public void run() throws RemoteException {
                // If the caller doesn't have permission then create and return the
                // "grant permission" intent instead of the "getAuthToken" intent.
                authenticator.getAuthToken(this, account, authTokenType, loginOptions);
            }

            @Override
            public void onResult(Bundle result) {
                if (result != null) {
                    String authToken = result.getString(AccountManager.KEY_AUTHTOKEN);
                    if (authToken != null) {
                        String name = result.getString(AccountManager.KEY_ACCOUNT_NAME);
                        String type = result.getString(AccountManager.KEY_ACCOUNT_TYPE);
                        if (TextUtils.isEmpty(type) || TextUtils.isEmpty(name)) {
                            onError(
                                    AccountManager.ERROR_CODE_INVALID_RESPONSE,
                                    "the type and name should not be empty");
                            return;
                        }
                        Account resultAccount = new Account(name, type);
                        if (!customTokens) {
                            saveAuthTokenToDatabase(accounts, resultAccount, authTokenType, authToken);
                        }
                        long expiryMillis =
                                result.getLong(AbstractAccountAuthenticator.KEY_CUSTOM_TOKEN_EXPIRY, 0L);
                        if (customTokens && expiryMillis > System.currentTimeMillis()) {
                            saveCachedToken(
                                    accounts, account, callerPkg, authTokenType, authToken, expiryMillis);
                        }
                    }

                    Intent intent = result.getParcelable(AccountManager.KEY_INTENT);
                    if (intent != null && notifyOnAuthFailure && !customTokens) {
                        //                            doNotification(
                        //                                    accounts,
                        //                                    account,
                        //
                        // result.getString(AccountManager.KEY_AUTH_FAILED_MESSAGE),
                        //                                    intent, "android", accounts.userId);
                    }
                }
                super.onResult(result);
            }
        }.bind();
    }

    @Override
    public void addAccount(
            IAccountManagerResponse response,
            String accountType,
            String authTokenType,
            String[] requiredFeatures,
            boolean expectActivityLaunch,
            Bundle optionsIn,
            int userId) {
        if (response == null) throw new IllegalArgumentException("response is null");
        if (accountType == null) throw new IllegalArgumentException("accountType is null");

        //        final int pid = Binder.getCallingPid();
        //        final int uid = Binder.getCallingUid();
        final Bundle options = (optionsIn == null) ? new Bundle() : optionsIn;
        //        options.putInt(AccountManager.KEY_CALLER_UID, uid);
        //        options.putInt(AccountManager.KEY_CALLER_PID, pid);

        BUserAccounts accounts = getUserAccounts(userId);
        new Session(
                accounts,
                response,
                accountType,
                expectActivityLaunch,
                true /* stripAuthTokenFromResult */,
                null /* accountName */,
                false /* authDetailsRequired */,
                true /* updateLastAuthenticationTime */) {
            @Override
            public void run() throws RemoteException {
                authenticator.addAccount(this, accountType, authTokenType, requiredFeatures, options);
            }

            @Override
            protected String toDebugString(long now) {
                return super.toDebugString(now)
                        + ", addAccount"
                        + ", accountType "
                        + accountType
                        + ", requiredFeatures "
                        + Arrays.toString(requiredFeatures);
            }
        }.bind();
    }

    @Override
    public void addAccountAsUser(
            IAccountManagerResponse response,
            String accountType,
            String authTokenType,
            String[] requiredFeatures,
            boolean expectActivityLaunch,
            Bundle options,
            int userId) {
        // ignore
    }

    @Override
    public void updateCredentials(
            IAccountManagerResponse response,
            Account account,
            String authTokenType,
            boolean expectActivityLaunch,
            Bundle loginOptions,
            int userId) {
        if (response == null) throw new IllegalArgumentException("response is null");
        if (account == null) throw new IllegalArgumentException("account is null");
        long identityToken = Binder.clearCallingIdentity();
        BUserAccounts accounts = getUserAccounts(userId);
        new Session(
                accounts,
                response,
                account.type,
                expectActivityLaunch,
                true /* stripAuthTokenFromResult */,
                account.name,
                false /* authDetailsRequired */,
                true /* updateLastCredentialTime */) {
            @Override
            public void run() throws RemoteException {
                authenticator.updateCredentials(this, account, authTokenType, loginOptions);
            }

            @Override
            protected String toDebugString(long now) {
                if (loginOptions != null) loginOptions.keySet();
                return super.toDebugString(now)
                        + ", updateCredentials"
                        + ", "
                        + account
                        + ", authTokenType "
                        + authTokenType
                        + ", loginOptions "
                        + loginOptions;
            }
        }.bind();
    }

    @Override
    public void editProperties(
            IAccountManagerResponse response,
            String accountType,
            boolean expectActivityLaunch,
            int userId) {
        if (response == null) throw new IllegalArgumentException("response is null");
        if (accountType == null) throw new IllegalArgumentException("accountType is null");

        BUserAccounts accounts = getUserAccounts(userId);
        new Session(
                accounts,
                response,
                accountType,
                expectActivityLaunch,
                true /* stripAuthTokenFromResult */,
                null /* accountName */,
                false /* authDetailsRequired */) {
            @Override
            public void run() throws RemoteException {
                authenticator.editProperties(this, accountType);
            }

            @Override
            protected String toDebugString(long now) {
                return super.toDebugString(now) + ", editProperties" + ", accountType " + accountType;
            }
        }.bind();
    }

    @Override
    public void confirmCredentialsAsUser(
            IAccountManagerResponse response,
            Account account,
            Bundle options,
            boolean expectActivityLaunch,
            int userId) {
        // ignore
    }

    @Override
    public boolean accountAuthenticated(Account account, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        BUserAccounts userAccounts = getUserAccounts(userId);
        if (userAccounts == null) return false;
        return updateLastAuthenticatedTime(userAccounts, account);
    }

    @Override
    public void getAuthTokenLabel(
            IAccountManagerResponse response, String accountType, String authTokenType, int userId) {
        Preconditions.checkArgument(accountType != null, "accountType cannot be null");
        Preconditions.checkArgument(authTokenType != null, "authTokenType cannot be null");
        //        if (UserHandle.getAppId(callingUid) != Process.SYSTEM_UID) {
        //            throw new SecurityException("can only call from system");
        //        }
        BUserAccounts accounts = getUserAccounts(userId);
        new Session(
                accounts,
                response,
                accountType,
                false /* expectActivityLaunch */,
                false /* stripAuthTokenFromResult */,
                null /* accountName */,
                false /* authDetailsRequired */) {
            @Override
            protected String toDebugString(long now) {
                return super.toDebugString(now)
                        + ", getAuthTokenLabel"
                        + ", "
                        + accountType
                        + ", authTokenType "
                        + authTokenType;
            }

            @Override
            public void run() throws RemoteException {
                authenticator.getAuthTokenLabel(this, authTokenType);
            }

            @Override
            public void onResult(Bundle result) {
                if (result != null) {
                    String label = result.getString(AccountManager.KEY_AUTH_TOKEN_LABEL);
                    Bundle bundle = new Bundle();
                    bundle.putString(AccountManager.KEY_AUTH_TOKEN_LABEL, label);
                    super.onResult(bundle);
                } else {
                    super.onResult(result);
                }
            }
        }.bind();
    }

    @Override
    public Map getPackagesAndVisibilityForAccount(Account account, int userId) {
        return new HashMap<>();
    }

    protected void saveCachedToken(
            BUserAccounts accounts,
            Account account,
            String callerPkg,
            String tokenType,
            String token,
            long expiryMillis) {
        if (account == null || tokenType == null || callerPkg == null) {
            return;
        }
        TokenCache cache =
                new TokenCache(accounts.userId, account, callerPkg, tokenType, token, expiryMillis);
        synchronized (tokenCaches) {
            tokenCaches.add(cache);
        }
    }

    protected void saveAuthTokenToDatabase(
            BUserAccounts accounts, Account account, String authTokenType, String authToken) {
        if (accounts == null) return;
        synchronized (accounts.lock) {
            accounts.getAuthToken(account).put(authTokenType, authToken);
            saveAllAccounts();
        }
    }

    protected String readCachedTokenInternal(
            BUserAccounts accounts, Account account, String tokenType, String callingPackage) {
        long nowTime = System.currentTimeMillis();
        synchronized (tokenCaches) {
            Iterator<TokenCache> iterator = tokenCaches.iterator();
            while (iterator.hasNext()) {
                TokenCache next = iterator.next();

                if (next.userId == accounts.userId
                        && next.account.equals(account)
                        && next.authTokenType.equals(tokenType)
                        && next.packageName.equals(callingPackage)) {
                    if (next.expiryEpochMillis > nowTime) {
                        return next.authToken;
                    } else {
                        iterator.remove();
                    }
                }
            }
            return null;
        }
    }

    protected String readAuthTokenInternal(
            BUserAccounts accounts, Account account, String authTokenType) {
        if (accounts == null) return null;
        // If not cached yet - do slow path and sync with db if necessary
        synchronized (accounts.lock) {
            Map<String, String> authToken = accounts.getAuthToken(account);
            return authToken.get(authTokenType);
        }
    }

    private void completeCloningAccount(
            IAccountManagerResponse response,
            final Bundle accountCredentials,
            final Account account,
            final BUserAccounts targetUser,
            final int parentUserId) {
        new Session(
                targetUser,
                response,
                account.type,
                false,
                false /* stripAuthTokenFromResult */,
                account.name,
                false /* authDetailsRequired */) {
            @Override
            protected String toDebugString(long now) {
                return super.toDebugString(now) + ", getAccountCredentialsForClone" + ", " + account.type;
            }

            @Override
            public void run() throws RemoteException {
                // Confirm that the owner's account still exists before this step.
                for (Account acc : getAccounts(parentUserId, context.getPackageName())) {
                    if (acc.equals(account)) {
                        authenticator.addAccountFromCredentials(this, account, accountCredentials);
                        break;
                    }
                }
            }

            @Override
            public void onResult(Bundle result) {
                // TODO: Anything to do if if succedded?
                // TODO: If it failed: Show error notification? Should we remove the shadow
                // account to avoid retries?
                // TODO: what we do with the visibility?

                super.onResult(result);
            }

            @Override
            public void onError(int errorCode, String errorMessage) {
                super.onError(errorCode, errorMessage);
                // TODO: Show error notification to user
                // TODO: Should we remove the shadow account so that it doesn't keep trying?
            }
        }.bind();
    }

    public Account[] getAccounts(int userId, String opPackageName) {
        BUserAccounts userAccounts = getUserAccounts(userId);
        return userAccounts.accounts.toArray(new Account[]{});
    }

    @Override
    public boolean addAccountExplicitlyWithVisibility(
            Account account, String password, Bundle extras, Map packageToVisibility, int userId) {
        /*
         * Child users are not allowed to add accounts. Only the accounts that are shared by the
         * parent profile can be added to child profile.
         *
         * TODO: Only allow accounts that were shared to be added by a limited user.
         */
        // fails if the account already exists
        BUserAccounts accounts = getUserAccounts(userId);
        return addAccountInternal(
                accounts, account, password, extras, (Map<String, Integer>) packageToVisibility);
    }

    @Override
    public boolean setAccountVisibility(
            Account account, String packageName, int newVisibility, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        Objects.requireNonNull(packageName, "packageName cannot be null");
        BUserAccounts userAccounts = getUserAccounts(userId);
        if (userAccounts == null) return false;
        return setAccountVisibility(account, packageName, newVisibility, userAccounts);
    }

    @Override
    public int getAccountVisibility(Account account, String packageName, int userId) {
        Objects.requireNonNull(account, "account cannot be null");
        Objects.requireNonNull(packageName, "packageName cannot be null");
        BUserAccounts accounts = getUserAccounts(userId);
        if (AccountManager.PACKAGE_NAME_KEY_LEGACY_VISIBLE.equals(packageName)) {
            int visibility = getAccountVisibilityFromCache(account, packageName, accounts);
            if (AccountManager.VISIBILITY_UNDEFINED != visibility) {
                return visibility;
            } else {
                return AccountManager.VISIBILITY_USER_MANAGED_VISIBLE;
            }
        }
        if (AccountManager.PACKAGE_NAME_KEY_LEGACY_NOT_VISIBLE.equals(packageName)) {
            int visibility = getAccountVisibilityFromCache(account, packageName, accounts);
            if (AccountManager.VISIBILITY_UNDEFINED != visibility) {
                return visibility;
            } else {
                return AccountManager.VISIBILITY_USER_MANAGED_NOT_VISIBLE;
            }
        }
        return resolveAccountVisibility(account, packageName, accounts);
    }

    @Override
    public Map getAccountsAndVisibilityForPackage(String packageName, String accountType, int userId) {
        Map<Account, Integer> hashMap = new HashMap<>();
        BUserAccounts userAccounts = getUserAccounts(userId);
        synchronized (userAccounts.lock) {
            for (BAccount account : userAccounts.accounts) {
                if (account.account.type.equals(accountType)) {
                    Integer integer = userAccounts.getVisibility(account.account).get(packageName);
                    if (integer != null) hashMap.put(account.account, integer);
                }
            }
        }
        return hashMap;
    }

    @Override
    public void registerAccountListener(String[] accountTypes, String opPackageName, int userId) {
    }

    @Override
    public void unregisterAccountListener(String[] accountTypes, String opPackageName, int userId) {
    }

    private boolean addAccountInternal(
            BUserAccounts accounts,
            Account account,
            String password,
            Bundle extras,
            Map<String, Integer> packageToVisibility) {
        if (accounts == null) {
            accounts = new BUserAccounts();
        }
        synchronized (accounts.lock) {
            BAccount bAccount = accounts.getAccount(account);
            if (bAccount != null) {
                Slog.d(TAG, "skipping since insertExtra failed for key " + account);
                return false;
            }
            bAccount = accounts.addAccount(account);
            bAccount.password = password;
            if (extras != null) {
                for (String key : extras.keySet()) {
                    final String value = extras.getString(key);
                    bAccount.insertExtra(key, value);
                }
            }

            if (packageToVisibility != null) {
                for (Map.Entry<String, Integer> entry : packageToVisibility.entrySet()) {
                    setAccountVisibility(
                            account, entry.getKey() /* package */, entry.getValue() /* visibility */, accounts);
                }
            }
        }
        saveAllAccounts();
        return true;
    }

    private boolean setAccountVisibility(
            Account account, String packageName, int newVisibility, BUserAccounts accounts) {
        synchronized (accounts.lock) {
            BAccount bAccount = accounts.getAccount(account);
            if (bAccount == null) return false;

            bAccount.visibility.put(packageName, newVisibility);
            return true;
        }
    }

    protected Account[] getAccountsFromCache(
            BUserAccounts userAccounts,
            String accountType,
            String callingPackage,
            boolean includeManagedNotVisible) {
        if (accountType != null) {
            Account[] accounts;
            synchronized (userAccounts.lock) {
                accounts = userAccounts.getAccountsByType(accountType);
            }
            if (accounts == null) {
                return EMPTY_ACCOUNT_ARRAY;
            } else {
                return filterAccounts(
                        userAccounts,
                        Arrays.copyOf(accounts, accounts.length),
                        callingPackage,
                        includeManagedNotVisible);
            }
        } else {
            int totalLength = 0;
            Account[] accountsArray;
            synchronized (userAccountsMap) {
                for (BUserAccounts bUserAccounts : userAccountsMap.values()) {
                    totalLength += bUserAccounts.toAccounts().length;
                }

                if (totalLength == 0) {
                    return EMPTY_ACCOUNT_ARRAY;
                }
                accountsArray = new Account[totalLength];
                totalLength = 0;
                for (BUserAccounts bUserAccounts : userAccountsMap.values()) {
                    Account[] accountsOfType = bUserAccounts.toAccounts();
                    System.arraycopy(accountsOfType, 0, accountsArray, totalLength, accountsOfType.length);
                    totalLength += accountsOfType.length;
                }
            }
            return filterAccounts(userAccounts, accountsArray, callingPackage, includeManagedNotVisible);
        }
    }

    @NonNull
    private Account[] filterAccounts(
            BUserAccounts accounts,
            Account[] unfiltered,
            String callingPackage,
            boolean includeManagedNotVisible) {
        Map<Account, Integer> firstPass = new LinkedHashMap<>();
        for (Account account : unfiltered) {
            int visibility = resolveAccountVisibility(account, callingPackage, accounts);
            if ((visibility == AccountManager.VISIBILITY_VISIBLE
                    || visibility == AccountManager.VISIBILITY_USER_MANAGED_VISIBLE)
                    || (includeManagedNotVisible
                    && (visibility == AccountManager.VISIBILITY_USER_MANAGED_NOT_VISIBLE))) {
                firstPass.put(account, visibility);
            }
        }
        //        Map<Account, Integer> secondPass =
        //                filterSharedAccounts(accounts, firstPass, callingUid, callingPackage);
        //
        //        Account[] filtered = new Account[secondPass.size()];
        //        filtered = secondPass.keySet().toArray(filtered);
        return firstPass.keySet().toArray(new Account[]{});
    }

    /**
     * Method which handles default values for Account visibility.
     *
     * @param account     The account to check visibility.
     * @param packageName Package name to check visibility
     * @param accounts    UserAccount that currently hosts the account and application
     * @return Visibility value, the method never returns AccountManager.VISIBILITY_UNDEFINED
     */
    private Integer resolveAccountVisibility(
            Account account, @NonNull String packageName, BUserAccounts accounts) {
        if (accounts == null) {
            return AccountManager.VISIBILITY_NOT_VISIBLE;
        }
        BAccount bAccount = accounts.getAccount(account);
        if (bAccount == null) {
            return AccountManager.VISIBILITY_NOT_VISIBLE;
        }

        // Return stored value if it was set.
        int visibility = getAccountVisibilityFromCache(account, packageName, accounts);
        if (AccountManager.VISIBILITY_UNDEFINED != visibility) {
            return visibility;
        }
        return AccountManager.VISIBILITY_NOT_VISIBLE;
    }

    /**
     * Method returns visibility for given account and package name.
     *
     * @param account     The account to check visibility.
     * @param packageName Package name to check visibility.
     * @param accounts    UserAccount that currently hosts the account and application
     * @return Visibility value, AccountManager.VISIBILITY_UNDEFINED if no value was stored.
     */
    private int getAccountVisibilityFromCache(
            Account account, String packageName, BUserAccounts accounts) {
        synchronized (accounts.lock) {
            Map<String, Integer> accountVisibility =
                    getPackagesAndVisibilityForAccountLocked(account, accounts);
            Integer visibility = accountVisibility.get(packageName);
            return visibility != null ? visibility : AccountManager.VISIBILITY_UNDEFINED;
        }
    }

    private @NonNull Map<String, Integer> getPackagesAndVisibilityForAccountLocked(
            Account account, BUserAccounts accounts) {
        return accounts.getVisibility(account);
    }

    private void handleGetAccountsResult(
            IAccountManagerResponse response, Account[] accounts, String callingPackage, int userId) {

        if (needToStartChooseAccountActivity(accounts, callingPackage, userId)) {
            //            startChooseAccountActivityWithAccounts(response, accounts, callingPackage);
            return;
        }
        if (accounts.length == 1) {
            Bundle bundle = new Bundle();
            bundle.putString(AccountManager.KEY_ACCOUNT_NAME, accounts[0].name);
            bundle.putString(AccountManager.KEY_ACCOUNT_TYPE, accounts[0].type);
            onResult(response, bundle);
            return;
        }
        // No qualified account exists, return an empty Bundle.
        onResult(response, new Bundle());
    }

    private boolean needToStartChooseAccountActivity(
            Account[] accounts, String callingPackage, int userId) {
        if (accounts.length < 1) return false;
        if (accounts.length > 1) return true;
        Account account = accounts[0];
        BUserAccounts userAccounts = getUserAccounts(userId);
        int visibility = resolveAccountVisibility(account, callingPackage, userAccounts);
        return visibility == AccountManager.VISIBILITY_USER_MANAGED_NOT_VISIBLE;
    }

    private String readUserDataInternal(BUserAccounts accounts, Account account, String key) {
        if (accounts == null) return null;
        synchronized (accounts.lock) {
            Map<String, String> accountUserData = accounts.getAccountUserData(account);
            return accountUserData.get(key);
        }
    }

    public String readPasswordInternal(BUserAccounts accounts, Account account) {
        if (accounts == null) return null;
        synchronized (accounts.lock) {
            BAccount bAccount = accounts.getAccount(account);
            if (bAccount == null) return null;
            return bAccount.password;
        }
    }

    public BUserAccounts getUserAccounts(int userId) {
        synchronized (userAccountsMap) {
            BUserAccounts bUserAccounts = userAccountsMap.get(userId);
            if (bUserAccounts == null) {
                bUserAccounts = new BUserAccounts();
                userAccountsMap.put(userId, bUserAccounts);
            }
            return bUserAccounts;
        }
    }

    private boolean isAccountPresentForCaller(String accountName, String accountType, int userId) {
        BUserAccounts userAccounts = getUserAccounts(userId);
        if (userAccounts != null) {
            BAccount account = userAccounts.getAccount(new Account(accountName, accountType));
            return account != null;
        }
        return false;
    }

    private boolean removeAccountInternal(BUserAccounts accounts, Account account) {
        synchronized (accounts.lock) {
            boolean del = accounts.delAccount(account);
            if (del) {
                saveAllAccounts();
            }
            return del;
        }
    }

    public void loadAuthenticatorCache(String packageName) {
        authenticatorCache.authenticators.clear();
        Intent intent = new Intent(AccountManager.ACTION_AUTHENTICATOR_INTENT);
        if (packageName != null) {
            intent.setPackage(packageName);
        }
        generateServicesMap(
                pms.queryIntentServices(intent, PackageManager.GET_META_DATA, BUserHandle.USER_ALL), //原先是queryIntentServices 死马当活马医吧
                authenticatorCache.authenticators,
                new RegisteredServicesParser());
    }

    private void generateServicesMap(
            List<ResolveInfo> services,
            Map<String, AuthenticatorInfo> map,
            RegisteredServicesParser accountParser) {
        for (ResolveInfo info : services) {
            XmlResourceParser parser =
                    accountParser.getParser(
                            context, info.serviceInfo, AccountManager.AUTHENTICATOR_META_DATA_NAME);
            if (parser != null) {
                try {
                    AttributeSet attributeSet = Xml.asAttributeSet(parser);
                    int type;
                    while ((type = parser.next()) != XmlPullParser.END_DOCUMENT
                            && type != XmlPullParser.START_TAG) {
                        // Nothing to do
                    }
                    if (AccountManager.AUTHENTICATOR_ATTRIBUTES_NAME.equals(parser.getName())) {
                        AuthenticatorDescription desc =
                                parseAuthenticatorDescription(
                                        accountParser.getResources(context, info.serviceInfo.applicationInfo),
                                        info.serviceInfo.packageName,
                                        attributeSet);
                        if (desc != null) {
                            map.put(desc.type, new AuthenticatorInfo(desc, info.serviceInfo));
                        }
                    }
                } catch (Exception e) {
                    e.printStackTrace();
                }
            }
        }
    }

    private void onResult(IAccountManagerResponse response, Bundle result) {
        if (result == null) {
            Log.e(TAG, "the result is unexpectedly null", new Exception());
        }
        if (Log.isLoggable(TAG, Log.VERBOSE)) {
            Log.v(TAG, "BAccountManagerService calling onResult() on response " + response);
        }
        try {
            response.onResult(result);
        } catch (RemoteException e) {
            // if the caller is dead then there is no one to care about remote
            // exceptions
            if (Log.isLoggable(TAG, Log.VERBOSE)) {
                Log.v(TAG, "failure while notifying response", e);
            }
        }
    }

    private File getAccountsConfFile() {
        return new File(context.getFilesDir(), "accounts.conf");
    }

    private boolean updateLastAuthenticatedTime(BUserAccounts userAccounts, Account account) {
        userAccounts.updateLastAuthenticatedTime(account);
        return true;
    }

    private String getCallingPackageName() {
        // 临时解决方案，后续需要正确实现（Binder.getCallingUid() → 虚拟包名）
        return "unknown";
    }

    /**
     * 账号集合的过滤条件。用自建接口而不是 {@code java.util.function.Predicate}：
     * 后者需要 API 24，本模块 minSdk 23 且未开启 core library desugaring。
     */
    private interface AccountPredicate {
        boolean accept(BAccount account);
    }

    /**
     * 从 {@link BAccount} 里取出要返回的值（账号本身、或它的 authenticator 描述）。
     */
    private interface AccountValue<T> {
        T get(BAccount account);
    }

    private static final class AuthenticatorInfo {
        final AuthenticatorDescription desc;
        final ServiceInfo serviceInfo;

        AuthenticatorInfo(AuthenticatorDescription desc, ServiceInfo info) {
            this.desc = desc;
            this.serviceInfo = info;
        }
    }

    private static final class AuthenticatorCache {
        final Map<String, AuthenticatorInfo> authenticators = new HashMap<>();
    }

    private class RemoveAccountSession extends Session {
        final Account account;

        public RemoveAccountSession(
                BUserAccounts accounts,
                IAccountManagerResponse response,
                Account account,
                boolean expectActivityLaunch) {
            super(
                    accounts,
                    response,
                    account.type,
                    expectActivityLaunch,
                    true /* stripAuthTokenFromResult */,
                    account.name,
                    false /* authDetailsRequired */);
            this.account = account;
        }

        @Override
        protected String toDebugString(long now) {
            return super.toDebugString(now) + ", removeAccount" + ", account " + account;
        }

        @Override
        public void run() throws RemoteException {
            authenticator.getAccountRemovalAllowed(this, account);
        }

        @Override
        public void onResult(Bundle result) {
            if (result != null
                    && result.containsKey(AccountManager.KEY_BOOLEAN_RESULT)
                    && !result.containsKey(AccountManager.KEY_INTENT)) {
                final boolean removalAllowed = result.getBoolean(AccountManager.KEY_BOOLEAN_RESULT);
                if (removalAllowed) {
                    removeAccountInternal(accounts, account);
                }
                IAccountManagerResponse response = getResponseAndClose();
                if (response != null) {
                    if (Log.isLoggable(TAG, Log.VERBOSE)) {
                        Log.v(TAG, getClass().getSimpleName() + " calling onResult() on response " + response);
                    }
                    try {
                        response.onResult(result);
                    } catch (RemoteException e) {
                        Slog.e(TAG, "Error calling onResult()", e);
                    }
                }
            }
            super.onResult(result);
        }
    }

    private class GetAccountsByTypeAndFeatureSession extends Session {
        private final String[] features;
        private final int userId;
        private final String packageName;
        private final boolean includeManagedNotVisible;
        private volatile Account[] accountsOfType = null;
        private volatile ArrayList<Account> accountsWithFeatures = null;
        private volatile int currentAccount = 0;

        public GetAccountsByTypeAndFeatureSession(
                BUserAccounts accounts,
                IAccountManagerResponse response,
                String type,
                String[] features,
                int userId,
                String packageName,
                boolean includeManagedNotVisible) {
            super(
                    accounts,
                    response,
                    type,
                    false /* expectActivityLaunch */,
                    true /* stripAuthTokenFromResult */,
                    null /* accountName */,
                    false /* authDetailsRequired */);
            this.userId = userId;
            this.features = features;
            this.packageName = packageName;
            this.includeManagedNotVisible = includeManagedNotVisible;
        }

        @Override
        public void run() throws RemoteException {
            accountsOfType =
                    getAccountsFromCache(accounts, accountType, packageName, includeManagedNotVisible);
            // check whether each account matches the requested features
            accountsWithFeatures = new ArrayList<>(accountsOfType.length);
            currentAccount = 0;

            checkAccount();
        }

        public void checkAccount() {
            if (currentAccount >= accountsOfType.length) {
                sendResult();
                return;
            }

            final IAccountAuthenticator accountAuthenticator = authenticator;
            if (accountAuthenticator == null) {
                // It is possible that the authenticator has died, which is indicated by
                // authenticator being set to null. If this happens then just abort.
                // There is no need to send back a result or error in this case since
                // that already happened when authenticator was cleared.
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(
                            TAG,
                            "checkAccount: aborting session since we are no longer"
                                    + " connected to the authenticator, "
                                    + toDebugString());
                }
                return;
            }
            try {
                accountAuthenticator.hasFeatures(this, accountsOfType[currentAccount], features);
            } catch (RemoteException e) {
                onError(AccountManager.ERROR_CODE_REMOTE_EXCEPTION, "remote exception");
            }
        }

        @Override
        public void onResult(Bundle result) {
            numResults++;
            if (result == null) {
                onError(AccountManager.ERROR_CODE_INVALID_RESPONSE, "null bundle");
                return;
            }
            if (result.getBoolean(AccountManager.KEY_BOOLEAN_RESULT, false)) {
                accountsWithFeatures.add(accountsOfType[currentAccount]);
            }
            currentAccount++;
            checkAccount();
        }

        public void sendResult() {
            IAccountManagerResponse response = getResponseAndClose();
            if (response != null) {
                try {
                    Account[] accounts = new Account[accountsWithFeatures.size()];
                    for (int i = 0; i < accounts.length; i++) {
                        accounts[i] = accountsWithFeatures.get(i);
                    }
                    if (Log.isLoggable(TAG, Log.VERBOSE)) {
                        Log.v(TAG, getClass().getSimpleName() + " calling onResult() on response " + response);
                    }
                    Bundle result = new Bundle();
                    result.putParcelableArray(AccountManager.KEY_ACCOUNTS, accounts);
                    response.onResult(result);
                } catch (RemoteException e) {
                    // if the caller is dead then there is no one to care about remote exceptions
                    if (Log.isLoggable(TAG, Log.VERBOSE)) {
                        Log.v(TAG, "failure while notifying response", e);
                    }
                }
            }
        }

        @Override
        protected String toDebugString(long now) {
            return super.toDebugString(now)
                    + ", getAccountsByTypeAndFeatures"
                    + ", "
                    + (features != null ? TextUtils.join(",", features) : null);
        }
    }

    private abstract class Session extends IAccountAuthenticatorResponse.Stub
            implements IBinder.DeathRecipient, ServiceConnection {
        protected final BUserAccounts accounts;
        final String accountType;
        final boolean expectActivityLaunch;
        final long creationTime;
        final String accountName;
        // Indicates if we need to add auth details(like last credential time)
        final boolean authDetailsRequired;
        // If set, we need to update the last authenticated time. This is
        // currently
        // used on
        // successful confirming credentials.
        final boolean updateLastAuthenticatedTime;
        private final boolean stripAuthTokenFromResult;
        public int numResults = 0;
        IAccountManagerResponse response;
        IAccountAuthenticator authenticator = null;
        private int numRequestContinued = 0;
        private int numErrors = 0;

        public Session(
                BUserAccounts accounts,
                IAccountManagerResponse response,
                String accountType,
                boolean expectActivityLaunch,
                boolean stripAuthTokenFromResult,
                String accountName,
                boolean authDetailsRequired) {
            this(
                    accounts,
                    response,
                    accountType,
                    expectActivityLaunch,
                    stripAuthTokenFromResult,
                    accountName,
                    authDetailsRequired,
                    false /* updateLastAuthenticatedTime */);
        }

        public Session(
                BUserAccounts accounts,
                IAccountManagerResponse response,
                String accountType,
                boolean expectActivityLaunch,
                boolean stripAuthTokenFromResult,
                String accountName,
                boolean authDetailsRequired,
                boolean updateLastAuthenticatedTime) {
            super();
            // if (response == null) throw new IllegalArgumentException("response is null");
            if (accountType == null) throw new IllegalArgumentException("accountType is null");
            this.accounts = accounts;
            this.stripAuthTokenFromResult = stripAuthTokenFromResult;
            this.response = response;
            this.accountType = accountType;
            this.expectActivityLaunch = expectActivityLaunch;
            creationTime = SystemClock.elapsedRealtime();
            this.accountName = accountName;
            this.authDetailsRequired = authDetailsRequired;
            this.updateLastAuthenticatedTime = updateLastAuthenticatedTime;

            synchronized (sessions) {
                sessions.put(toString(), this);
            }
            if (response != null) {
                try {
                    response.asBinder().linkToDeath(this, 0 /* flags */);
                } catch (RemoteException e) {
                    this.response = null;
                    binderDied();
                }
            }
        }

        IAccountManagerResponse getResponseAndClose() {
            if (this.response == null) {
                // this session has already been closed
                return null;
            }
            IAccountManagerResponse response = this.response;
            close(); // this clears response so we need to save the response before this call
            return response;
        }

        /**
         * Checks Intents, supplied via KEY_INTENT, to make sure that they don't violate our security
         * policy.
         *
         * <p>In particular we want to make sure that the Authenticator doesn't try to trick users into
         * launching arbitrary intents on the device via by tricking to click authenticator supplied
         * entries in the system Settings app.
         */
        protected boolean checkKeyIntent(int authUid, Intent intent) {
            // Explicitly set an empty ClipData to ensure that we don't offer to
            // promote any Uris contained inside for granting purposes
            if (intent.getClipData() == null) {
                intent.setClipData(ClipData.newPlainText(null, null));
            }
            intent.setFlags(
                    intent.getFlags()
                            & ~(Intent.FLAG_GRANT_READ_URI_PERMISSION
                            | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                            | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION));
            long bid = Binder.clearCallingIdentity();
            try {
                ResolveInfo resolveInfo = pms.resolveActivity(intent, 0, null, accounts.userId);
                return resolveInfo != null;
                // check hasSignatureCapability
            } finally {
                Binder.restoreCallingIdentity(bid);
            }
        }

        private void close() {
            synchronized (sessions) {
                if (sessions.remove(toString()) == null) {
                    // the session was already closed, so bail out now
                    return;
                }
            }
            if (response != null) {
                // stop listening for response deaths
                response.asBinder().unlinkToDeath(this, 0 /* flags */);

                // clear this so that we don't accidentally send any further results
                response = null;
            }
            cancelTimeout();
            unbind();
        }

        @Override
        public void binderDied() {
            response = null;
            close();
        }

        protected String toDebugString() {
            return toDebugString(SystemClock.elapsedRealtime());
        }

        protected String toDebugString(long now) {
            return "Session: expectLaunch "
                    + expectActivityLaunch
                    + ", connected "
                    + (authenticator != null)
                    + ", stats ("
                    + numResults
                    + "/"
                    + numRequestContinued
                    + "/"
                    + numErrors
                    + ")"
                    + ", lifetime "
                    + ((now - creationTime) / 1000.0);
        }

        void bind() {
            if (Log.isLoggable(TAG, Log.VERBOSE)) {
                Log.v(TAG, "initiating bind to authenticator type " + accountType);
            }
            if (!bindToAuthenticator(accountType)) {
                Log.d(TAG, "bind attempt failed for " + toDebugString());
                onError(AccountManager.ERROR_CODE_REMOTE_EXCEPTION, "bind failure");
            }
        }

        private void unbind() {
            if (authenticator != null) {
                authenticator = null;
                context.unbindService(this);
            }
        }

        public void cancelTimeout() {
            handler.removeMessages(MESSAGE_TIMED_OUT, this);
        }

        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
            authenticator = IAccountAuthenticator.Stub.asInterface(service);
            try {
                run();
            } catch (RemoteException e) {
                onError(AccountManager.ERROR_CODE_REMOTE_EXCEPTION, "remote exception");
            }
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            authenticator = null;
            closeWithError(
                    AccountManager.ERROR_CODE_REMOTE_EXCEPTION,
                    "disconnected",
                    "Session.onServiceDisconnected: caught RemoteException while responding");
        }

        public abstract void run() throws RemoteException;

        public void onTimedOut() {
            closeWithError(
                    AccountManager.ERROR_CODE_REMOTE_EXCEPTION,
                    "timeout",
                    "Session.onTimedOut: caught RemoteException while responding");
        }

        /**
         * 关闭会话并把错误回给调用方。
         *
         * <p>调用方进程已死时没人接收这个异常，只能在 verbose 日志里留痕——这个 try/catch
         * 模板原先在 {@link #onServiceDisconnected} 和 {@link #onTimedOut} 里各写了一遍。</p>
         */
        private void closeWithError(int errorCode, String errorMessage, String logMessage) {
            IAccountManagerResponse response = getResponseAndClose();
            if (response == null) {
                return;
            }
            try {
                response.onError(errorCode, errorMessage);
            } catch (RemoteException e) {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, logMessage, e);
                }
            }
        }

        @Override
        public void onResult(Bundle result) {
            numResults++;
            Intent intent = null;
            if (result != null) {
                boolean isSuccessfulConfirmCreds =
                        result.getBoolean(AccountManager.KEY_BOOLEAN_RESULT, false);
                boolean isSuccessfulUpdateCredsOrAddAccount =
                        result.containsKey(AccountManager.KEY_ACCOUNT_NAME)
                                && result.containsKey(AccountManager.KEY_ACCOUNT_TYPE);
                // We should only update lastAuthenticated time, if
                // updateLastAuthenticatedTime is true and the confirmRequest
                // or updateRequest was successful
                boolean needUpdate =
                        updateLastAuthenticatedTime
                                && (isSuccessfulConfirmCreds || isSuccessfulUpdateCredsOrAddAccount);
                if (needUpdate || authDetailsRequired) {
                    boolean accountPresent =
                            isAccountPresentForCaller(accountName, accountType, accounts.userId);
                    if (needUpdate && accountPresent) {
                        updateLastAuthenticatedTime(accounts, new Account(accountName, accountType));
                    }
                    if (authDetailsRequired) {
                        long lastAuthenticatedTime = -1;
                        if (accountPresent) {
                            lastAuthenticatedTime =
                                    accounts.findAccountLastAuthenticatedTime(
                                            new Account(accountName, accountType));
                        }
                        result.putLong(AccountManager.KEY_LAST_AUTHENTICATED_TIME, lastAuthenticatedTime);
                    }
                }
            }
            if (result != null && (intent = result.getParcelable(AccountManager.KEY_INTENT)) != null) {
                if (!checkKeyIntent(Binder.getCallingUid(), intent)) {
                    onError(AccountManager.ERROR_CODE_INVALID_RESPONSE, "invalid intent in bundle returned");
                    return;
                }
            }
            if (result != null && !TextUtils.isEmpty(result.getString(AccountManager.KEY_AUTHTOKEN))) {
                String accountName = result.getString(AccountManager.KEY_ACCOUNT_NAME);
                String accountType = result.getString(AccountManager.KEY_ACCOUNT_TYPE);
                if (!TextUtils.isEmpty(accountName) && !TextUtils.isEmpty(accountType)) {
                    Account account = new Account(accountName, accountType);
                    //                    cancelNotification(getSigninRequiredNotificationId(accounts,
                    // account),
                    //                            new UserHandle(accounts.userId));
                }
            }
            IAccountManagerResponse response;
            if (expectActivityLaunch
                    && result != null
                    && result.containsKey(AccountManager.KEY_INTENT)) {
                response = this.response;
            } else {
                response = getResponseAndClose();
            }
            if (response != null) {
                try {
                    if (result == null) {
                        if (Log.isLoggable(TAG, Log.VERBOSE)) {
                            Log.v(TAG, getClass().getSimpleName() + " calling onError() on response " + response);
                        }
                        response.onError(AccountManager.ERROR_CODE_INVALID_RESPONSE, "null bundle returned");
                    } else {
                        if (stripAuthTokenFromResult) {
                            result.remove(AccountManager.KEY_AUTHTOKEN);
                        }
                        if (Log.isLoggable(TAG, Log.VERBOSE)) {
                            Log.v(
                                    TAG, getClass().getSimpleName() + " calling onResult() on response " + response);
                        }
                        if ((result.getInt(AccountManager.KEY_ERROR_CODE, -1) > 0) && (intent == null)) {
                            // All AccountManager error codes are greater than 0
                            response.onError(
                                    result.getInt(AccountManager.KEY_ERROR_CODE),
                                    result.getString(AccountManager.KEY_ERROR_MESSAGE));
                        } else {
                            response.onResult(result);
                        }
                    }
                } catch (RemoteException e) {
                    // if the caller is dead then there is no one to care about remote exceptions
                    if (Log.isLoggable(TAG, Log.VERBOSE)) {
                        Log.v(TAG, "failure while notifying response", e);
                    }
                }
            }
        }

        @Override
        public void onRequestContinued() {
            numRequestContinued++;
        }

        @Override
        public void onError(int errorCode, String errorMessage) {
            numErrors++;
            IAccountManagerResponse response = getResponseAndClose();
            if (response != null) {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, getClass().getSimpleName() + " calling onError() on response " + response);
                }
                try {
                    response.onError(errorCode, errorMessage);
                } catch (RemoteException e) {
                    if (Log.isLoggable(TAG, Log.VERBOSE)) {
                        Log.v(TAG, "Session.onError: caught RemoteException while responding", e);
                    }
                }
            } else {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, "Session.onError: already closed");
                }
            }
        }

        /**
         * find the component name for the authenticator and initiate a bind if no authenticator or the
         * bind fails then return false, otherwise return true
         */
        private boolean bindToAuthenticator(String authenticatorType) {
            AuthenticatorInfo authenticatorInfo =
                    authenticatorCache.authenticators.get(authenticatorType);
            if (authenticatorInfo == null) {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, "there is no authenticator for " + authenticatorType + ", bailing out");
                }
                return false;
            }

            //            if (!isLocalUnlockedUser(accounts.userId)
            //                    && !authenticatorInfo.componentInfo.directBootAware) {
            //                Slog.w(TAG, "Blocking binding to authenticator " +
            // authenticatorInfo.componentName
            //                        + " which isn't encryption aware");
            //                return false;
            //            }

            Intent intent = new Intent();
            intent.setAction(AccountManager.ACTION_AUTHENTICATOR_INTENT);
            ComponentName componentName =
                    new ComponentName(
                            authenticatorInfo.serviceInfo.packageName, authenticatorInfo.serviceInfo.name);
            intent.setComponent(componentName);
            // call userId
            intent.putExtra("_B_|_UserId", accounts.userId);

            if (Log.isLoggable(TAG, Log.VERBOSE)) {
                Log.v(TAG, "performing bindService to " + componentName);
            }
            int flags = Context.BIND_AUTO_CREATE;
            //            if (authenticatorCache.getBindInstantServiceAllowed(accounts.userId)) {
            //                flags |= Context.BIND_ALLOW_INSTANT;
            //            }
            if (!context.bindService(intent, this, flags)) {
                if (Log.isLoggable(TAG, Log.VERBOSE)) {
                    Log.v(TAG, "bindService to " + componentName + " failed");
                }
                return false;
            }

            return true;
        }
    }
}
