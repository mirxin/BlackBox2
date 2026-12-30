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
package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.IInterface;

/**
 * Host-identity wrapper for real IContentProvider binders (real Binder shell, not reflect.Proxy,
 * which would abort under CheckJNI). wrap(IInterface, String) is called reflectively from
 * ActivityManagerStub, so its signature must stay.
 */
public final class ContentProviderStub {

    private ContentProviderStub() {
    }

    /** Returns null for null provider; returns the raw provider if wrapping fails. */
    public static IInterface wrap(IInterface provider, String hostPackageName) {
        return ProviderCallBridge.wrap(provider, hostPackageName, false);
    }

    public static boolean isWrapped(IInterface provider) {
        return ProviderCallBridge.isWrapped(provider);
    }
}
