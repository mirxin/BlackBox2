package xin.micro.blackbox.utils.compat;

import android.content.ContentProviderClient;
import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.os.Build.VERSION;
import android.os.Bundle;
import android.os.RemoteException;
import android.os.SystemClock;

/**
 * @author Lody
 */
public class ContentProviderCompat {

    public static Bundle call(Context context, Uri uri, String method, String arg, Bundle extras, int retryCount) throws IllegalAccessException {
        if (VERSION.SDK_INT < Build.VERSION_CODES.JELLY_BEAN_MR1) {
            return context.getContentResolver().call(uri, method, arg, extras);
        }
        // 服务端进程（:black）可能被 Android 11+ 的 Cached Apps Freezer 冻结。
        // 冻结时 binder 调用会立刻失败并抛 DeadObjectException
        // ("Transaction failed because process frozen")，而 acquire 拿到的连接
        // 可能还是缓存里的旧连接，于是 call 直接失败。
        //
        // 每次重试都重新 acquire：这一步会重新走 system_server 的 getContentProvider，
        // AMS 由此把承载该 provider 的 :black 进程重新算进前台/可感知的 oom_adj，
        // 从而解冻它；随后再一次 call 才能成功。
        int attempts = Math.max(1, retryCount);
        RemoteException lastError = null;
        for (int attempt = 0; attempt < attempts; attempt++) {
            ContentProviderClient client = acquireContentProviderClientRetry(context, uri, 1);
            try {
                if (client == null) {
                    android.util.Log.e("BlackBoxCore", "[ContentProviderCompat] Failed to acquire client for " + uri);
                    throw new IllegalAccessException("ContentProviderClient is null for " + uri);
                }
                return client.call(method, arg, extras);
            } catch (RemoteException e) {
                lastError = e;
                android.util.Log.e("BlackBoxCore", "[ContentProviderCompat] RemoteException for " + uri
                        + " (attempt " + (attempt + 1) + "/" + attempts + ")", e);
                if (attempt < attempts - 1) {
                    SystemClock.sleep(50L * (attempt + 1));
                }
            } finally {
                releaseQuietly(client);
            }
        }
        throw new IllegalAccessException(lastError != null ? lastError.getMessage() : ("call failed for " + uri));
    }


    private static ContentProviderClient acquireContentProviderClient(Context context, Uri uri) {
        try {
            if (VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN) {
                return context.getContentResolver().acquireUnstableContentProviderClient(uri);
            }
            return context.getContentResolver().acquireContentProviderClient(uri);
        } catch (SecurityException e) {
            e.printStackTrace();
        }
        return null;
    }

    public static ContentProviderClient acquireContentProviderClientRetry(Context context, Uri uri, int retryCount) {
        ContentProviderClient client = acquireContentProviderClient(context, uri);
        if (client == null) {
            int retry = 0;
            while (retry < retryCount && client == null) {
                SystemClock.sleep(100);
                retry++;
                client = acquireContentProviderClient(context, uri);
            }
        }
        return client;
    }

    public static ContentProviderClient acquireContentProviderClientRetry(Context context, String name, int retryCount) {
        ContentProviderClient client = acquireContentProviderClient(context, name);
        if (client == null) {
            int retry = 0;
            while (retry < retryCount && client == null) {
                SystemClock.sleep(100);
                retry++;
                client = acquireContentProviderClient(context, name);
            }
        }
        return client;
    }

    private static ContentProviderClient acquireContentProviderClient(Context context, String name) {
        if (VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN) {
            return context.getContentResolver().acquireUnstableContentProviderClient(name);
        }
        return context.getContentResolver().acquireContentProviderClient(name);
    }

    private static void releaseQuietly(ContentProviderClient client) {
        if (client != null) {
            try {
                if (VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                    client.close();
                } else {
                    client.release();
                }
            } catch (Exception ignored) {
            }
        }
    }
}