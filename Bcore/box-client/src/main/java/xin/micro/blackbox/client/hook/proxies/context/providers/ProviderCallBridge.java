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

import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

import mirror.android.content.ContentProviderNative;

/**
 * Binder shell around IContentProvider: rewrites the identity first arg (AttributionSource on
 * API 31+, String callingPkg before) to the host, forwards the tail untouched. Real Binder,
 * never reflect.Proxy (CheckJNI abort); settingsMode handles CALL locally via SettingsProviderStub.
 */
final class ProviderCallBridge extends Binder {

    private static final String TAG = "ProviderCallBridge";
    private static final String DESCRIPTOR = "android.content.IContentProvider";

    private static final int FALLBACK_CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20;

    // Transactions whose first arg is caller identity; getType/getStreamTypes/getTypeAsync have none.
    private static final String[] IDENTITY_FIRST_ARG = {
            "QUERY", "INSERT", "DELETE", "UPDATE", "BULK_INSERT", "OPEN_FILE",
            "OPEN_ASSET_FILE", "APPLY_BATCH", "CALL", "OPEN_TYPED_ASSET_FILE",
            "CANONICALIZE", "UNCANONICALIZE", "REFRESH", "CHECK_URI_PERMISSION",
            "CANONICALIZE_ASYNC", "UNCANONICALIZE_ASYNC"
    };

    // API 31+ fallback transaction codes, used only when interface field reflection fails.
    private static final Object[][] MODERN_FALLBACK_CODES = {
            {"QUERY", IBinder.FIRST_CALL_TRANSACTION + 0},
            {"INSERT", IBinder.FIRST_CALL_TRANSACTION + 2},
            {"DELETE", IBinder.FIRST_CALL_TRANSACTION + 3},
            {"UPDATE", IBinder.FIRST_CALL_TRANSACTION + 9},
            {"BULK_INSERT", IBinder.FIRST_CALL_TRANSACTION + 12},
            {"OPEN_FILE", IBinder.FIRST_CALL_TRANSACTION + 13},
            {"OPEN_ASSET_FILE", IBinder.FIRST_CALL_TRANSACTION + 14},
            {"APPLY_BATCH", IBinder.FIRST_CALL_TRANSACTION + 19},
            {"CALL", IBinder.FIRST_CALL_TRANSACTION + 20},
            {"OPEN_TYPED_ASSET_FILE", IBinder.FIRST_CALL_TRANSACTION + 22},
            {"CANONICALIZE", IBinder.FIRST_CALL_TRANSACTION + 24},
            {"UNCANONICALIZE", IBinder.FIRST_CALL_TRANSACTION + 25},
            {"REFRESH", IBinder.FIRST_CALL_TRANSACTION + 26},
            {"CHECK_URI_PERMISSION", IBinder.FIRST_CALL_TRANSACTION + 27},
            {"CANONICALIZE_ASYNC", IBinder.FIRST_CALL_TRANSACTION + 29},
            {"UNCANONICALIZE_ASYNC", IBinder.FIRST_CALL_TRANSACTION + 30},
    };

    // Transaction code -> first arg is AttributionSource (false = String pkg).
    private static volatile Map<Integer, Boolean> rewriteCodes;
    private static volatile int cachedCallCode = -1;
    private static int failureLogs;
    private static Method setHandlingTransactionOverride;
    private static Field handlingTransactionField;
    private static boolean transactionApiResolved;
    private static final Object TRANSACTION_OVERRIDE_LOCK = new Object();
    private static int transactionOverrideUsers;
    private final IBinder target;
    private final String hostPackageName;
    private final boolean settingsMode;

    private ProviderCallBridge(IBinder target, String hostPackageName, boolean settingsMode) {
        this.target = target;
        this.hostPackageName = hostPackageName;
        this.settingsMode = settingsMode;
    }

    /** Returns null for null provider; returns the raw provider if wrapping fails. */
    static IInterface wrap(IInterface provider, String hostPackageName, boolean settingsMode) {
        if (provider == null) {
            return null;
        }
        try {
            IBinder binder = provider.asBinder();
            if (binder == null) {
                return provider;
            }
            if (binder instanceof ProviderCallBridge) {
                // Avoid double wrapping (nested shells would hide settings handling).
                return provider;
            }
            ProviderCallBridge bridge = new ProviderCallBridge(binder, hostPackageName, settingsMode);
            IInterface wrapped = ContentProviderNative.asInterface.call(bridge);
            if (wrapped == null) {
                Log.w(TAG, "ContentProviderNative.asInterface unavailable, keep the raw provider");
                return provider;
            }
            return wrapped;
        } catch (Throwable t) {
            Log.w(TAG, "unable to wrap provider, keep the raw provider", t);
            return provider;
        }
    }

    static boolean isWrapped(IInterface provider) {
        try {
            return provider != null && provider.asBinder() instanceof ProviderCallBridge;
        } catch (Throwable t) {
            return false;
        }
    }

    private static void swallowSettingsSecurityException(Parcel reply) {
        if (reply == null) {
            return;
        }
        try {
            reply.setDataPosition(0);
            reply.readException();
            reply.setDataPosition(0);
        } catch (SecurityException se) {
            try {
                reply.setDataPosition(0);
                reply.setDataSize(0);
                reply.writeNoException();
                reply.writeBundle(null);
                reply.setDataPosition(0);
            } catch (Throwable ignored) {
                // Cannot rewrite reply; let the original exception surface.
            }
        } catch (Throwable t) {
            try {
                reply.setDataPosition(0);
            } catch (Throwable ignored) {
                // Best effort.
            }
        }
    }

    private static void resolveCodes() {
        if (rewriteCodes != null) {
            return;
        }
        synchronized (ProviderCallBridge.class) {
            if (rewriteCodes != null) {
                return;
            }
            final Map<Integer, Boolean> codes = new HashMap<>();
            final boolean attribution = Build.VERSION.SDK_INT >= 31;
            final Set<String> wanted = new HashSet<>();
            for (String name : IDENTITY_FIRST_ARG) {
                wanted.add(name);
            }
            boolean discovered = false;
            try {
                Class<?> iface = Class.forName(DESCRIPTOR);
                for (Field field : iface.getDeclaredFields()) {
                    String fieldName = field.getName();
                    if (!fieldName.endsWith("_TRANSACTION") || field.getType() != int.class) {
                        continue;
                    }
                    String name = fieldName.substring(0, fieldName.length() - "_TRANSACTION".length());
                    if (!wanted.contains(name)) {
                        continue;
                    }
                    try {
                        // Fields are public static final; setAccessible is only a ROM fallback.
                        int transaction;
                        try {
                            transaction = field.getInt(null);
                        } catch (Throwable ignoredAccess) {
                            field.setAccessible(true);
                            transaction = field.getInt(null);
                        }
                        codes.put(transaction, attribution);
                        discovered = true;
                    } catch (Throwable ignored) {
                        // Skip unreadable field.
                    }
                }
            } catch (Throwable t) {
                Log.w(TAG, "unable to read IContentProvider constants: " + t);
            }
            if (!discovered && attribution) {
                for (Object[] row : MODERN_FALLBACK_CODES) {
                    if (wanted.contains((String) row[0])) {
                        codes.put((Integer) row[1], Boolean.TRUE);
                    }
                }
            }
            if (codes.isEmpty()) {
                Log.w(TAG, "no IContentProvider transaction codes resolved; "
                        + "provider calls will be forwarded without rewriting");
            }
            rewriteCodes = codes;
        }
    }

    private static int callCode() {
        if (cachedCallCode != -1) {
            return cachedCallCode;
        }
        resolveCodes();
        int code = FALLBACK_CALL_TRANSACTION;
        // CALL_TRANSACTION read separately because rewriteCodes stores only a boolean.
        try {
            Class<?> iface = Class.forName(DESCRIPTOR);
            Field field = iface.getDeclaredField("CALL_TRANSACTION");
            try {
                code = field.getInt(null);
            } catch (Throwable ignoredAccess) {
                field.setAccessible(true);
                code = field.getInt(null);
            }
        } catch (Throwable ignored) {
            // Use fallback if reflection fails.
        }
        cachedCallCode = code;
        return code;
    }

    private static void logFailure(Throwable t) {
        if (failureLogs < 5) {
            failureLogs++;
            Log.w(TAG, "provider rewrite failed, forward raw transaction: " + t);
        }
    }

    /** Android 14+ AttributionSource(Parcel) checks isDirectlyHandlingTransaction(), which is unset
     *  for local Binder targets; override only around local transact. */
    private static void resolveTransactionApi() {
        if (transactionApiResolved) {
            return;
        }
        synchronized (ProviderCallBridge.class) {
            if (transactionApiResolved) {
                return;
            }
            try {
                setHandlingTransactionOverride = Binder.class.getDeclaredMethod(
                        "setIsDirectlyHandlingTransactionOverride", boolean.class);
                setHandlingTransactionOverride.setAccessible(true);
            } catch (Throwable t) {
                setHandlingTransactionOverride = null;
                try {
                    // Android 14 has no setter method; set the static field instead.
                    handlingTransactionField = Binder.class.getDeclaredField(
                            "sIsHandlingBinderTransaction");
                    handlingTransactionField.setAccessible(true);
                } catch (Throwable ignored) {
                    handlingTransactionField = null;
                    Log.w(TAG, "Binder transaction override unavailable: " + t);
                }
            }
            transactionApiResolved = true;
        }
    }

    private static void setHandlingTransactionOverride(boolean value) {
        try {
            if (setHandlingTransactionOverride != null) {
                setHandlingTransactionOverride.invoke(null, value);
            } else if (handlingTransactionField != null) {
                handlingTransactionField.setBoolean(null, value);
            }
        } catch (Throwable t) {
            // Override unavailable; keep default behavior.
        }
    }

    private boolean forward(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        resolveTransactionApi();
        if (!(target instanceof Binder)
                || (setHandlingTransactionOverride == null && handlingTransactionField == null)) {
            return target.transact(code, data, reply, flags);
        }
        synchronized (TRANSACTION_OVERRIDE_LOCK) {
            if (transactionOverrideUsers++ == 0) {
                setHandlingTransactionOverride(true);
            }
        }
        try {
            return target.transact(code, data, reply, flags);
        } finally {
            synchronized (TRANSACTION_OVERRIDE_LOCK) {
                if (--transactionOverrideUsers == 0) {
                    setHandlingTransactionOverride(false);
                }
            }
        }
    }

    @Override
    public String getInterfaceDescriptor() {
        // Keep real descriptor; queryLocalInterface stays null so asInterface() yields ContentProviderProxy.
        return DESCRIPTOR;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        if (data == null) {
            return forward(code, null, reply, flags);
        }
        try {
            resolveCodes();
            final Boolean attributionFirst = rewriteCodes.get(code);
            if (attributionFirst == null) {
                // No identity arg (getType, getStreamTypes, ... or unknown): forward raw.
                data.setDataPosition(0);
                return forward(code, data, reply, flags);
            }

            final int start = data.dataPosition();
            data.enforceInterface(DESCRIPTOR);
            final int afterToken = data.dataPosition();

            Object source = null;
            String legacyPackage = null;
            if (attributionFirst) {
                source = AttributionSourceHelper.readAttributionSource(data);
                AttributionSourceHelper.rewriteAttributionSource(source, hostPackageName);
            } else {
                legacyPackage = data.readString();
            }
            final int tailStart = data.dataPosition();

            if (settingsMode && code == callCode()) {
                // CALL payload: authority, method, stringArg, extras (same on both versions).
                final String authority = data.readString();
                final String method = data.readString();
                final String stringArg = data.readString();
                final Bundle extras = data.readBundle();
                if (data.dataPosition() == data.dataSize()) {
                    final Bundle handled = SettingsProviderStub.handleCall(
                            method, stringArg, extras);
                    if (handled != null) {
                        if (reply != null) {
                            reply.writeNoException();
                            reply.writeBundle(handled);
                        }
                        return true;
                    }
                } else {
                    // Unexpected layout: forward raw instead of splicing misaligned data.
                    Log.w(TAG, "unrecognized settings call payload, forward raw transaction");
                    data.setDataPosition(0);
                    return forward(code, data, reply, flags);
                }
            }

            // Rebuild parcel: original header/token + rewritten identity + untouched tail.
            final Parcel out = Parcel.obtain();
            try {
                out.appendFrom(data, start, afterToken - start);
                if (attributionFirst) {
                    if (!(source instanceof Parcelable)) {
                        // Rewrite impossible; forward raw rather than splice bad data.
                        out.recycle();
                        data.setDataPosition(0);
                        return forward(code, data, reply, flags);
                    }
                    ((Parcelable) source).writeToParcel(out, 0);
                } else {
                    out.writeString(hostPackageName != null ? hostPackageName : legacyPackage);
                }
                final int tailLength = data.dataSize() - tailStart;
                if (tailLength > 0) {
                    out.appendFrom(data, tailStart, tailLength);
                }
                out.setDataPosition(0);
                final boolean ok = forward(code, out, reply, flags);
                if (settingsMode && code == callCode()) {
                    // Unhandled settings CALL may still be rejected; only CALL has a Bundle reply shape.
                    swallowSettingsSecurityException(reply);
                }
                return ok;
            } finally {
                out.recycle();
            }
        } catch (Throwable t) {
            // Any parse/splice failure falls back to forwarding the raw transaction.
            logFailure(t);
            try {
                data.setDataPosition(0);
                return forward(code, data, reply, flags);
            } catch (RemoteException e) {
                throw e;
            } catch (Throwable inner) {
                throw new RemoteException();
            }
        }
    }

    @Override
    public String toString() {
        return "ProviderCallBridge{" + target + (settingsMode ? ", settings" : "") + "}";
    }
}
