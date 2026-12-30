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
package xin.micro.blackbox.client.hook.proxies.context;

import android.net.Uri;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** Content service: guest-authority calls are truncated locally; real ones are re-asked via NativeCalls. */
public final class ContentServiceStub {
    private static final String TAG = "ContentServiceStub";
    private static final String DESCRIPTOR = "android.content.IContentService";
    private static final String SERVICE = "content";

    private ContentServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; content hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerContentObserver", new RegisterContentObserverHook());
            hooks.put("notifyChange", new NotifyChangeHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register content hooks", t);
        }
    }

    private static boolean isAppUri(Uri uri) {
        if (uri == null) {
            return false;
        }
        String authority = uri.getAuthority();
        return authority != null
                && BPackageManager.get().resolveContentProvider(authority, 0, BClient.getUserId()) != null;
    }

    // Replace 0 placeholder user-id args with the real process user id.
    private static void replaceFirstUserId(Object[] args) {
        int realUserId = BUserHandle.getUserId(Process.myUid());
        if (realUserId == 0 || args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof Integer && (int) args[i] == 0) {
                args[i] = realUserId;
                return;
            }
        }
    }

    private static void replaceLastUserId(Object[] args) {
        int realUserId = BUserHandle.getUserId(Process.myUid());
        if (realUserId == 0 || args == null) {
            return;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof Integer && (int) args[i] == 0) {
                args[i] = realUserId;
                return;
            }
        }
    }

    static final class RegisterContentObserverHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Uri && isAppUri((Uri) args[0])) {
                // Void truncation: null with returnsNullResult() == true.
                return null;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 5) {
                // targetSdk 22 keeps legacy behavior on the real service.
                args[4] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceFirstUserId(args);
            return NativeCalls.callUnchecked(SERVICE, "registerContentObserver", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class NotifyChangeHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Uri uri = null;
            if (args != null && args.length > 0) {
                if (BuildCompat.isR()) {
                    Uri[] uris = args[0] instanceof Uri[] ? (Uri[]) args[0] : null;
                    uri = uris != null && uris.length > 0 ? uris[0] : null;
                } else if (args[0] instanceof Uri) {
                    uri = (Uri) args[0];
                }
            }
            if (isAppUri(uri)) {
                return null;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 6) {
                args[5] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceLastUserId(args);
            if (BuildCompat.isR()) {
                // R+ appends the calling package; replace the last String arg with the host package.
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            return NativeCalls.callUnchecked(SERVICE, "notifyChange", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
