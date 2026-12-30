/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.managers;

import android.accounts.Account;
import android.accounts.AuthenticatorDescription;
import android.accounts.IAccountManagerResponse;
import android.os.Bundle;

import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.server.accounts.IBAccountManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BAccountManager extends BlackManager<IBAccountManagerService> {

    private static final BAccountManager manager = new BAccountManager();

    public static BAccountManager get() {
        return manager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.ACCOUNT_MANAGER;
    }

    public String getPassword(Account account) {
        return call(s -> s.getPassword(account, BClient.getUserId()), null);
    }

    public String getUserData(Account account, String key) {
        return call(s -> s.getUserData(account, key, BClient.getUserId()), null);
    }

    public AuthenticatorDescription[] getAuthenticatorTypes() {
        return call(s -> s.getAuthenticatorTypes(BClient.getUserId()), null);
    }

    public Account[] getAccountsForPackage(String packageName, int uid) {
        return call(s -> s.getAccountsForPackage(packageName, uid, BClient.getUserId()), null);
    }

    public Account[] getAccountsByTypeForPackage(String type, String packageName) {
        return call(s -> s.getAccountsByTypeForPackage(type, packageName, BClient.getUserId()), null);
    }

    public Account[] getAccountsAsUser(String accountType) {
        return call(s -> s.getAccountsAsUser(accountType, BClient.getUserId()), null);
    }

    public void getAccountByTypeAndFeatures(IAccountManagerResponse response, String accountType, String[] features) {
        run(s -> s.getAccountByTypeAndFeatures(response, accountType, features, BClient.getUserId()));
    }

    public void getAccountsByFeatures(IAccountManagerResponse response, String accountType, String[] features) {
        run(s -> s.getAccountsByFeatures(response, accountType, features, BClient.getUserId()));
    }

    public boolean addAccountExplicitly(Account account, String password, Bundle extras) {
        return call(s -> s.addAccountExplicitly(account, password, extras, BClient.getUserId()), false);
    }

    public void removeAccountAsUser(IAccountManagerResponse response, Account account, boolean expectActivityLaunch) {
        run(s -> s.removeAccountAsUser(response, account, expectActivityLaunch, BClient.getUserId()));
    }

    public boolean removeAccountExplicitly(Account account) {
        return call(s -> s.removeAccountExplicitly(account, BClient.getUserId()), false);
    }

    public void copyAccountToUser(IAccountManagerResponse response, Account account, int userFrom, int userTo) {
        run(s -> s.copyAccountToUser(response, account, userFrom, userTo));
    }

    public void invalidateAuthToken(String accountType, String authToken) {
        run(s -> s.invalidateAuthToken(accountType, authToken, BClient.getUserId()));
    }

    public String peekAuthToken(Account account, String authTokenType) {
        return call(s -> s.peekAuthToken(account, authTokenType, BClient.getUserId()), null);
    }

    public void setAuthToken(Account account, String authTokenType, String authToken) {
        run(s -> s.setAuthToken(account, authTokenType, authToken, BClient.getUserId()));
    }

    public void setPassword(Account account, String password) {
        run(s -> s.setPassword(account, password, BClient.getUserId()));
    }

    public void clearPassword(Account account) {
        run(s -> s.clearPassword(account, BClient.getUserId()));
    }

    public void setUserData(Account account, String key, String value) {
        run(s -> s.setUserData(account, key, value, BClient.getUserId()));
    }

    public void updateAppPermission(Account account, String authTokenType, int uid, boolean value) {
        run(s -> s.updateAppPermission(account, authTokenType, uid, value));
    }

    public void getAuthToken(IAccountManagerResponse response, Account account, String authTokenType, boolean notifyOnAuthFailure, boolean expectActivityLaunch, Bundle options) {
        run(s -> s.getAuthToken(response, account, authTokenType, notifyOnAuthFailure, expectActivityLaunch, options, BClient.getUserId()));
    }

    public void addAccount(IAccountManagerResponse response, String accountType, String authTokenType, String[] requiredFeatures, boolean expectActivityLaunch, Bundle options) {
        run(s -> s.addAccount(response, accountType, authTokenType, requiredFeatures, expectActivityLaunch, options, BClient.getUserId()));
    }

    public void addAccountAsUser(IAccountManagerResponse response, String accountType, String authTokenType, String[] requiredFeatures, boolean expectActivityLaunch, Bundle options) {
        run(s -> s.addAccountAsUser(response, accountType, authTokenType, requiredFeatures, expectActivityLaunch, options, BClient.getUserId()));
    }

    public void updateCredentials(IAccountManagerResponse response, Account account, String authTokenType, boolean expectActivityLaunch, Bundle options) {
        run(s -> s.updateCredentials(response, account, authTokenType, expectActivityLaunch, options, BClient.getUserId()));
    }

    public void editProperties(IAccountManagerResponse response, String accountType, boolean expectActivityLaunch) {
        run(s -> s.editProperties(response, accountType, expectActivityLaunch, BClient.getUserId()));
    }

    public void confirmCredentialsAsUser(IAccountManagerResponse response, Account account, Bundle options, boolean expectActivityLaunch) {
        run(s -> s.confirmCredentialsAsUser(response, account, options, expectActivityLaunch, BClient.getUserId()));
    }

    public boolean accountAuthenticated(Account account) {
        return call(s -> s.accountAuthenticated(account, BClient.getUserId()), false);
    }

    public void getAuthTokenLabel(IAccountManagerResponse response, String accountType, String authTokenType) {
        run(s -> s.getAuthTokenLabel(response, accountType, authTokenType, BClient.getUserId()));
    }

    public Map getPackagesAndVisibilityForAccount(Account account) {
        return call(s -> s.getPackagesAndVisibilityForAccount(account, BClient.getUserId()), null);
    }

    public boolean addAccountExplicitlyWithVisibility(Account account, String password, Bundle extras, Map visibility) {
        return call(s -> s.addAccountExplicitlyWithVisibility(account, password, extras, visibility, BClient.getUserId()), false);
    }

    public boolean setAccountVisibility(Account a, String packageName, int newVisibility) {
        return call(s -> s.setAccountVisibility(a, packageName, newVisibility, BClient.getUserId()), false);
    }

    public int getAccountVisibility(Account a, String packageName) {
        return call(s -> s.getAccountVisibility(a, packageName, BClient.getUserId()), 0);
    }

    public Map getAccountsAndVisibilityForPackage(String packageName, String accountType) {
        return call(s -> s.getAccountsAndVisibilityForPackage(packageName, accountType, BClient.getUserId()), null);
    }

    public void registerAccountListener(String[] accountTypes, String opPackageName) {
        run(s -> s.registerAccountListener(accountTypes, opPackageName, BClient.getUserId()));
    }

    public void unregisterAccountListener(String[] accountTypes, String opPackageName) {
        run(s -> s.unregisterAccountListener(accountTypes, opPackageName, BClient.getUserId()));
    }
}
