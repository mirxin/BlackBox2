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
package xin.micro.blackbox.client.hook.provider;

import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ProviderInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.Parcelable;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.PathRedirect;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Guest URI -> host FileProvider URI. Real PMS has never installed guest providers, so the host
 * (the caller uid) has no grant rights for guest authorities and UriGrantsManagerService would
 * throw SecurityException over Binder; guest file URIs fail the same check. Resolve the file and
 * re-encode it under the host's own FileProvider authority instead.
 */
public class FileProviderHandler {

    private static final String TAG = "FileProviderHandler";

    // Chooser nesting cap: ACTION_CHOOSER > ACTION_SEND > EXTRA_STREAM plus one spare.
    private static final int MAX_DEPTH = 3;

    // Flags meaning the guest intended to grant the URI to the receiver.
    private static final int URI_GRANT_FLAGS = Intent.FLAG_GRANT_READ_URI_PERMISSION
            | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
            | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION;

    /**
     * Rewrites guest URIs in data, ClipData, EXTRA_STREAM and nested chooser intents; returns a
     * shallow copy only when something changed (the guest may still be using the original).
     */
    public static Intent sanitizeIntent(Intent intent) {
        if (intent == null || !BuildCompat.isN()) {
            return intent;
        }
        return sanitizeDepth(intent, 0);
    }

    /** Returns the host URI, or null if the URI is not a guest URI or cannot be resolved. */
    public static Uri convertGuestUri(Context context, Uri uri) {
        if (uri == null || !BuildCompat.isN()) {
            return null;
        }
        return convertGuestUriInternal(context, uri);
    }

    public static boolean isGuestUri(Uri uri) {
        if (uri == null) {
            return false;
        }
        String scheme = uri.getScheme();
        if ("content".equals(scheme)) {
            return isGuestAuthority(uri.getAuthority());
        }
        return false;
    }

    private static boolean isGuestAuthority(String authority) {
        if (authority == null) {
            return false;
        }
        List<ProviderInfo> providers = BClient.getProviders();
        if (providers == null) {
            return false;
        }
        for (ProviderInfo provider : providers) {
            if (provider != null && authority.equals(provider.authority)) {
                return true;
            }
        }
        return false;
    }

    private static Intent sanitizeDepth(Intent intent, int depth) {
        Intent copy = new Intent(intent);
        // Intent(Intent) shallow-copies extras and drops the ClassLoader; guest Parcelable extras fail without it.
        Bundle source = intent.getExtras();
        if (source != null) {
            ClassLoader loader = source.getClassLoader();
            if (loader != null) {
                copy.setExtrasClassLoader(loader);
            }
        }
        return sanitizeInPlace(copy, depth) ? copy : intent;
    }

    private static boolean sanitizeInPlace(Intent intent, int depth) {
        Context context = hostContext();
        if (context == null) {
            return false;
        }
        final boolean grantUris = (intent.getFlags() & URI_GRANT_FLAGS) != 0;
        boolean changed = false;

        Uri data = intent.getData();
        if (data != null) {
            Uri converted = convertGuestUriInternal(context, data);
            if (converted != null) {
                // setData() clears the type, which APK-install intents rely on.
                intent.setDataAndType(converted, intent.getType());
                changed = true;
            } else if (isGuestUri(data)) {
                Log.w(TAG, "drop unconvertible intent data: " + data);
                // Keep the type when clearing data.
                intent.setDataAndType(null, intent.getType());
                changed = true;
            }
        }

        changed |= sanitizeClipData(intent, context);
        changed |= sanitizeExtras(intent, context, depth);

        if (changed && !grantUris) {
            // No guest grant flag: target would get an unreadable URI, so add a read grant.
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        }
        return changed;
    }

    private static boolean sanitizeClipData(Intent intent, Context context) {
        ClipData clip = intent.getClipData();
        if (clip == null || clip.getItemCount() == 0) {
            return false;
        }
        ArrayList<ClipData.Item> items = new ArrayList<>(clip.getItemCount());
        boolean changed = false;
        for (int i = 0; i < clip.getItemCount(); i++) {
            ClipData.Item item = clip.getItemAt(i);
            Uri uri = item.getUri();
            if (uri == null) {
                items.add(item);
                continue;
            }
            Uri converted = convertGuestUriInternal(context, uri);
            if (converted != null) {
                items.add(new ClipData.Item(converted));
                changed = true;
            } else if (isGuestUri(uri)) {
                // Unconvertible guest URI would fail real grant checks; drop the item.
                Log.w(TAG, "drop unconvertible clip uri: " + uri);
                changed = true;
            } else {
                items.add(item);
            }
        }
        if (!changed) {
            return false;
        }
        if (items.isEmpty()) {
            intent.setClipData(null);
            return true;
        }
        ClipData replaced = new ClipData(clip.getDescription(), items.get(0));
        for (int i = 1; i < items.size(); i++) {
            replaced.addItem(items.get(i));
        }
        intent.setClipData(replaced);
        return true;
    }

    @SuppressWarnings("deprecation") // Bundle#get is the only way to get ArrayList<Uri> without ClassCastException
    private static boolean sanitizeExtras(Intent intent, Context context, int depth) {
        Bundle extras = intent.getExtras();
        if (extras == null) {
            return false;
        }
        boolean changed = false;

        // EXTRA_STREAM may also be mirrored into ClipData; handle both.
        Object stream = extras.get(Intent.EXTRA_STREAM);
        if (stream instanceof Uri uri) {
            Uri converted = convertGuestUriInternal(context, uri);
            if (converted != null) {
                intent.putExtra(Intent.EXTRA_STREAM, converted);
                changed = true;
            } else if (isGuestUri(uri)) {
                Log.w(TAG, "drop unconvertible EXTRA_STREAM: " + uri);
                intent.removeExtra(Intent.EXTRA_STREAM);
                changed = true;
            }
        } else if (stream instanceof ArrayList) {
            ArrayList<?> list = (ArrayList<?>) stream;
            ArrayList<Parcelable> replaced = new ArrayList<>(list.size());
            boolean listChanged = false;
            for (Object element : list) {
                if (element instanceof Uri) {
                    Uri converted = convertGuestUriInternal(context, (Uri) element);
                    if (converted != null) {
                        replaced.add(converted);
                        listChanged = true;
                        continue;
                    }
                    if (isGuestUri((Uri) element)) {
                        Log.w(TAG, "drop unconvertible EXTRA_STREAM item: " + element);
                        listChanged = true;
                        continue;
                    }
                }
                if (element instanceof Parcelable) {
                    replaced.add((Parcelable) element);
                }
            }
            if (listChanged) {
                intent.putParcelableArrayListExtra(Intent.EXTRA_STREAM, replaced);
                changed = true;
            }
        }

        if (depth < MAX_DEPTH) {
            Object nested = extras.get(Intent.EXTRA_INTENT);
            if (nested instanceof Intent) {
                Intent inner = sanitizeDepth((Intent) nested, depth + 1);
                if (inner != (Intent) nested) {
                    intent.putExtra(Intent.EXTRA_INTENT, inner);
                    changed = true;
                }
            }
            Object initial = extras.get(Intent.EXTRA_INITIAL_INTENTS);
            if (initial instanceof Parcelable[] array) {
                Parcelable[] replaced = new Parcelable[array.length];
                boolean arrayChanged = false;
                for (int i = 0; i < array.length; i++) {
                    if (array[i] instanceof Intent) {
                        Intent inner = sanitizeDepth((Intent) array[i], depth + 1);
                        replaced[i] = inner;
                        arrayChanged |= inner != array[i];
                    } else {
                        replaced[i] = array[i];
                    }
                }
                if (arrayChanged) {
                    intent.putExtra(Intent.EXTRA_INITIAL_INTENTS, replaced);
                    changed = true;
                }
            }
        }
        return changed;
    }

    private static Uri convertGuestUriInternal(Context context, Uri uri) {
        final String scheme = uri.getScheme();
        if ("content".equals(scheme)) {
            if (!isGuestAuthority(uri.getAuthority())) {
                return null;
            }
            File file = resolveGuestFile(context, uri);
            return file == null ? null : toHostUri(file);
        }
        if ("file".equals(scheme)) {
            // file:// grants fail real checks too: guest paths live outside the host's real dirs.
            String path = uri.getPath();
            if (path == null || path.isEmpty() || path.charAt(0) != '/') {
                return null;
            }
            File file = new File(mapToRealPath(path));
            if (!file.isAbsolute()) {
                return null;
            }
            // Host FileProvider opens with host uid; only proxy files the guest itself can see.
            if (!file.exists()) {
                return null;
            }
            return toHostUri(file);
        }
        return null;
    }

    private static String mapToRealPath(String path) {
        String mapped = PathRedirect.mapPath(path);
        return mapped != null ? mapped : path;
    }

    private static File resolveGuestFile(Context context, Uri uri) {
        String authority = uri.getAuthority();
        List<ProviderInfo> providers = BClient.getProviders();
        if (providers != null) {
            for (ProviderInfo provider : providers) {
                if (provider == null || provider.authority == null
                        || !provider.authority.equals(authority)) {
                    continue;
                }
                try {
                    File file = FileProvider.getFileForUri(context, provider.authority, uri);
                    if (file != null && file.exists()) {
                        return file;
                    }
                } catch (Throwable ignored) {
                    // Provider <paths> does not cover this file; try fallbacks.
                }
            }
        }
        File byPath = resolveFileByPath(uri);
        return byPath != null ? byPath : resolveFileByOpening(context, uri);
    }

    // Fallback: treat the URI path as an absolute path (MT-style providers).
    private static File resolveFileByPath(Uri uri) {
        String path = uri.getPath();
        if (path == null || path.isEmpty() || path.charAt(0) != '/') {
            return null;
        }
        File file = new File(path);
        try {
            return file.exists() ? file : null;
        } catch (Throwable t) {
            return null;
        }
    }

    // Fallback: open through the guest provider and resolve the real path via /proc/self/fd.
    private static File resolveFileByOpening(Context context, Uri uri) {
        ParcelFileDescriptor pfd = null;
        try {
            pfd = context.getContentResolver().openFileDescriptor(uri, "r");
            if (pfd == null) {
                return null;
            }
            String real = Os.readlink("/proc/self/fd/" + pfd.getFd());
            if (real == null || real.isEmpty()) {
                return null;
            }
            int deleted = real.indexOf(" (deleted)");
            if (deleted > 0) {
                real = real.substring(0, deleted);
            }
            File file = new File(real);
            return file.isAbsolute() ? file : null;
        } catch (Throwable t) {
            return null;
        } finally {
            if (pfd != null) {
                try {
                    pfd.close();
                } catch (Throwable ignored) {
                    // Close is best effort.
                }
            }
        }
    }

    // PathRedirect maps logical paths back to the virtual tree; server FileProvider has root-path "/".
    private static Uri toHostUri(File file) {
        String path = mapToRealPath(file.getAbsolutePath());
        try {
            Uri viaService = BStorageManager.get().getUriForFile(path);
            if (viaService != null) {
                return viaService;
            }
        } catch (Throwable ignored) {
            // Service unavailable; fall back to local construction.
        }
        Context context = hostContext();
        if (context == null) {
            return null;
        }
        try {
            return FileProvider.getUriForFile(context, StubManifest.getStubFileProvider(),
                    new File(path));
        } catch (Throwable t) {
            Log.w(TAG, "getUriForFile failed: " + path, t);
            return null;
        }
    }

    private static Context hostContext() {
        Context context = BClient.getApplication();
        if (context == null) {
            context = ClientCore.getInstance().getContext();
        }
        return context;
    }
}
