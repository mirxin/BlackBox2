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
package xin.micro.blackbox.client.hook.proxies.view;

import android.content.ComponentName;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.StubManifest;

// IAutoFillManager hooks: redirect ComponentName to a stub activity, rewrite caller pkg/userId.
public final class AutofillManagerStub {
    private static final String TAG = "AutofillManagerStub";
    private static final String DESCRIPTOR = "android.view.autofill.IAutoFillManager";
    private static final String SERVICE = "autofill";

    private AutofillManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; autofill hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("startSession", new ReplaceComponentHook("startSession"));
            hooks.put("isServiceEnabled", new ReplaceLastPkgHook(SERVICE, "isServiceEnabled"));
            hooks.put("addClient", new ReplaceLastUserIdHook("addClient"));
            hooks.put("removeClient", new ReplaceLastUserIdHook("removeClient"));
            hooks.put("updateSession", new ReplaceLastUserIdHook("updateSession"));
            hooks.put("finishSession", new ReplaceLastUserIdHook("finishSession"));
            hooks.put("cancelSession", new ReplaceLastUserIdHook("cancelSession"));
            hooks.put("setAuthenticationResult",
                    new ReplaceLastUserIdHook("setAuthenticationResult"));
            hooks.put("setHasCallback", new ReplaceLastUserIdHook("setHasCallback"));
            hooks.put("disableOwnedAutofillServices",
                    new ReplaceLastUserIdHook("disableOwnedAutofillServices"));
            hooks.put("isServiceSupported", new ReplaceLastUserIdHook("isServiceSupported"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register autofill hooks", t);
        }
    }

    // All methods are void; args are rewritten before the real call.
    abstract static class RealCallHook extends BinderMethodHook {
        final String method;

        RealCallHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return NativeCalls.callUnchecked(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class ReplaceLastUserIdHook extends RealCallHook {
        ReplaceLastUserIdHook(String method) {
            super(method);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            return NativeCalls.callUnchecked(SERVICE, method, args);
        }
    }

    static final class ReplaceComponentHook extends RealCallHook {
        ReplaceComponentHook(String method) {
            super(method);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof ComponentName) {
                        args[i] = new ComponentName(
                                ClientCore.getInstance().getHostPackageName(),
                                StubManifest.getStubActivity(BClient.getVpid()));
                    }
                }
            }
            return super.beforeHook(args);
        }
    }
}
