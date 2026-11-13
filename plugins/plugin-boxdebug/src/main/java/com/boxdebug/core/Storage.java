package com.boxdebug.core;

import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * 跨进程保留的轻量状态：关注类、记录下来的内存地址、默认的空间。
 * Hook 本身只在当前进程有效，不持久化。
 */
public final class Storage {

    private static final String TAG = "BoxDebugStorage";
    private static final String FILE_NAME = "boxdebug-state.json";
    private static final String KEY_FOLLOWED = "followedClasses";
    private static final String KEY_SAVED = "savedAddresses";
    private static final String KEY_SPACE = "space";

    /** 访客是 Java 应用还是纯 native 进程。纯 native 进程没有 Java space。 */
    public static final int SPACE_JAVA = 0;
    public static final int SPACE_NATIVE = 1;

    public interface Listener {
        void onFollowedClassesChanged();

        default void onSavedAddressesChanged() {
        }
    }

    private final File file;
    private final Set<String> followedClasses = new LinkedHashSet<>();
    private final List<SavedAddress> savedAddresses = new ArrayList<>();
    private final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();
    private int space = SPACE_NATIVE;

    public Storage(File pluginDir) {
        this.file = new File(pluginDir, FILE_NAME);
        load();
    }

    public void addListener(Listener listener) {
        if (listener != null && !listeners.contains(listener)) {
            listeners.add(listener);
        }
    }

    public void removeListener(Listener listener) {
        listeners.remove(listener);
    }

    public synchronized boolean isFollowed(String className) {
        return className != null && followedClasses.contains(className);
    }

    public synchronized List<String> getFollowedClasses() {
        return new ArrayList<>(followedClasses);
    }

    public boolean toggleFollowed(String className) {
        boolean followed;
        synchronized (this) {
            if (className == null || className.isEmpty()) {
                return false;
            }
            if (followedClasses.contains(className)) {
                followedClasses.remove(className);
                followed = false;
            } else {
                followedClasses.add(className);
                followed = true;
            }
            saveLocked();
        }
        notifyChanged();
        return followed;
    }

    public void setFollowed(String className, boolean followed) {
        boolean changed = false;
        synchronized (this) {
            if (className == null || className.isEmpty()) {
                return;
            }
            if (followed) {
                changed = followedClasses.add(className);
            } else {
                changed = followedClasses.remove(className);
            }
            if (changed) {
                saveLocked();
            }
        }
        if (changed) {
            notifyChanged();
        }
    }

    public synchronized int getSpace() {
        return space;
    }

    public void setSpace(int space) {
        boolean changed;
        synchronized (this) {
            if (space != SPACE_JAVA && space != SPACE_NATIVE) {
                return;
            }
            changed = this.space != space;
            this.space = space;
            if (changed) {
                saveLocked();
            }
        }
        if (changed) {
            notifyChanged();
        }
    }

    public synchronized List<SavedAddress> getSavedAddresses() {
        return Collections.unmodifiableList(new ArrayList<>(savedAddresses));
    }

    public synchronized boolean isSaved(long address) {
        for (SavedAddress saved : savedAddresses) {
            if (saved.address == address) {
                return true;
            }
        }
        return false;
    }

    /** 记录地址。已存在时只更新类型与备注。 */
    public void saveAddress(long address, ValueType type, String note) {
        if (address == 0) {
            return;
        }
        synchronized (this) {
            for (SavedAddress saved : savedAddresses) {
                if (saved.address == address) {
                    saved.typeCode = type.code;
                    if (note != null) {
                        saved.note = note;
                    }
                    saveLocked();
                    notifySaved();
                    return;
                }
            }
            savedAddresses.add(0, new SavedAddress(address, type, note));
            saveLocked();
        }
        notifySaved();
    }

    public void removeAddress(long address) {
        boolean changed;
        synchronized (this) {
            changed = savedAddresses.removeIf(saved -> saved.address == address);
            if (changed) {
                saveLocked();
            }
        }
        if (changed) {
            notifySaved();
        }
    }

    public void renameAddress(long address, String note) {
        boolean changed = false;
        synchronized (this) {
            for (SavedAddress saved : savedAddresses) {
                if (saved.address == address) {
                    saved.note = note == null ? "" : note;
                    changed = true;
                    break;
                }
            }
            if (changed) {
                saveLocked();
            }
        }
        if (changed) {
            notifySaved();
        }
    }

    private void notifyChanged() {
        for (Listener listener : listeners) {
            try {
                listener.onFollowedClassesChanged();
            } catch (Throwable error) {
                Log.w(TAG, "follow listener failed", error);
            }
        }
    }

    private void notifySaved() {
        for (Listener listener : listeners) {
            try {
                listener.onSavedAddressesChanged();
            } catch (Throwable error) {
                Log.w(TAG, "saved listener failed", error);
            }
        }
    }

    private void load() {
        if (!file.isFile()) {
            return;
        }
        try (InputStream input = new FileInputStream(file)) {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int read;
            while ((read = input.read(buffer)) != -1) {
                output.write(buffer, 0, read);
            }
            JSONObject root = new JSONObject(new String(output.toByteArray(), StandardCharsets.UTF_8));
            synchronized (this) {
                JSONArray array = root.optJSONArray(KEY_FOLLOWED);
                followedClasses.clear();
                if (array != null) {
                    for (int i = 0; i < array.length(); i++) {
                        String value = array.optString(i, "");
                        if (!value.isEmpty()) {
                            followedClasses.add(value);
                        }
                    }
                }
                savedAddresses.clear();
                JSONArray saved = root.optJSONArray(KEY_SAVED);
                if (saved != null) {
                    for (int i = 0; i < saved.length(); i++) {
                        JSONObject item = saved.optJSONObject(i);
                        if (item == null) {
                            continue;
                        }
                        SavedAddress address = new SavedAddress();
                        address.address = item.optLong("address", 0);
                        address.typeCode = item.optInt("type", ValueType.DWORD.code);
                        address.note = item.optString("note", "");
                        address.timeMillis = item.optLong("time", 0);
                        if (address.address != 0) {
                            savedAddresses.add(address);
                        }
                    }
                }
                space = root.optInt(KEY_SPACE, SPACE_NATIVE) == SPACE_JAVA
                        ? SPACE_JAVA : SPACE_NATIVE;
            }
        } catch (Throwable error) {
            Log.w(TAG, "unable to read " + file, error);
        }
    }

    private void saveLocked() {
        try {
            JSONObject root = new JSONObject();
            JSONArray array = new JSONArray();
            for (String className : followedClasses) {
                array.put(className);
            }
            root.put(KEY_FOLLOWED, array);

            JSONArray saved = new JSONArray();
            for (SavedAddress address : savedAddresses) {
                JSONObject item = new JSONObject();
                item.put("address", address.address);
                item.put("type", address.typeCode);
                item.put("note", address.note);
                item.put("time", address.timeMillis);
                saved.put(item);
            }
            root.put(KEY_SAVED, saved);
            root.put(KEY_SPACE, space);

            byte[] bytes = root.toString().getBytes(StandardCharsets.UTF_8);

            File parent = file.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                Log.w(TAG, "unable to create " + parent);
                return;
            }
            File temporary = new File(file.getAbsolutePath() + ".tmp");
            try (FileOutputStream output = new FileOutputStream(temporary)) {
                output.write(bytes);
                output.flush();
            }
            if (!temporary.renameTo(file)) {
                try (FileOutputStream output = new FileOutputStream(file)) {
                    output.write(bytes);
                    output.flush();
                }
                //noinspection ResultOfMethodCallIgnored
                temporary.delete();
            }
        } catch (Throwable error) {
            Log.w(TAG, "unable to save " + file, error);
        }
    }

    public List<String> snapshotFollowedClasses() {
        synchronized (this) {
            return Collections.unmodifiableList(new ArrayList<>(followedClasses));
        }
    }
}
