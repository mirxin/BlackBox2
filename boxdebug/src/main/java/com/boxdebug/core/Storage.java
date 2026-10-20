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

/** 关注类等需要跨进程保留的轻量状态。Hook 本身只在当前进程有效，不持久化。 */
public final class Storage {

    private static final String TAG = "BoxDebugStorage";
    private static final String FILE_NAME = "boxdebug-state.json";
    private static final String KEY_FOLLOWED = "followedClasses";

    public interface Listener {
        void onFollowedClassesChanged();
    }

    private final File file;
    private final Set<String> followedClasses = new LinkedHashSet<>();
    private final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();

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

    private void notifyChanged() {
        for (Listener listener : listeners) {
            try {
                listener.onFollowedClassesChanged();
            } catch (Throwable error) {
                Log.w(TAG, "follow listener failed", error);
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
            JSONArray array = root.optJSONArray(KEY_FOLLOWED);
            if (array == null) {
                return;
            }
            synchronized (this) {
                followedClasses.clear();
                for (int i = 0; i < array.length(); i++) {
                    String value = array.optString(i, "");
                    if (!value.isEmpty()) {
                        followedClasses.add(value);
                    }
                }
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
