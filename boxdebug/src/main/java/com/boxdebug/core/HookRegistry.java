package com.boxdebug.core;

import android.app.Application;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.luckypray.dexkit.result.MethodData;

import java.lang.reflect.Constructor;
import java.lang.reflect.Member;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CopyOnWriteArrayList;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/** 当前进程内的 Hook 注册表，同时负责把调用记录投递到主线程。 */
public final class HookRegistry {

    private static final String TAG = "BoxDebugHooks";

    public interface Listener {
        void onHooksChanged();

        void onCallAdded(HookRecord record);
    }

    private final Application application;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Map<String, HookRecord> hooks = new LinkedHashMap<>();
    private final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();

    public HookRegistry(Application application) {
        this.application = application;
    }

    public void addListener(Listener listener) {
        if (listener != null && !listeners.contains(listener)) {
            listeners.add(listener);
        }
    }

    public void removeListener(Listener listener) {
        listeners.remove(listener);
    }

    public synchronized List<HookRecord> getHooks() {
        return new ArrayList<>(hooks.values());
    }

    public synchronized HookRecord getHook(String key) {
        return hooks.get(key);
    }

    public synchronized boolean isHooked(String key) {
        return hooks.containsKey(key);
    }

    public synchronized HookRecord hook(MethodData methodData) throws Throwable {
        if (methodData == null) {
            throw new IllegalArgumentException("methodData == null");
        }
        if (methodData.isStaticInitializer()) {
            throw new IllegalArgumentException("<clinit> 不支持 Hook");
        }
        String key = methodData.getDescriptor();
        HookRecord existing = hooks.get(key);
        if (existing != null) {
            return existing;
        }

        ClassLoader classLoader = application.getClassLoader();
        Member target;
        if (methodData.isConstructor()) {
            target = methodData.getConstructorInstance(classLoader);
        } else {
            target = methodData.getMethodInstance(classLoader);
        }

        HookRecord record = new HookRecord(methodData);
        HookCallback callback = (handle, receiver, args) -> {
            try {
                record.addCall(args);
                notifyCallAdded(record);
            } catch (Throwable error) {
                Log.w(TAG, "unable to record call for " + record.displayName(), error);
            }
            return handle.invokeOriginal(receiver, args);
        };

        HookHandle handle;
        if (target instanceof Constructor) {
            handle = LSPlantHook.hookConstructor((Constructor<?>) target, callback);
        } else if (target instanceof Method) {
            handle = LSPlantHook.hookMethod((Method) target, callback);
        } else {
            throw new IllegalStateException("不支持的目标: " + target);
        }
        record.setHandle(handle);
        hooks.put(key, record);
        notifyHooksChanged();
        return record;
    }

    public synchronized boolean unhook(String key) {
        HookRecord record = hooks.remove(key);
        if (record == null) {
            return false;
        }
        try {
            HookHandle handle = record.getHandle();
            if (handle != null) {
                handle.unhook();
            }
        } catch (Throwable error) {
            Log.w(TAG, "unhook failed: " + key, error);
        }
        notifyHooksChanged();
        return true;
    }

    private void notifyHooksChanged() {
        mainHandler.post(() -> {
            for (Listener listener : listeners) {
                try {
                    listener.onHooksChanged();
                } catch (Throwable error) {
                    Log.w(TAG, "hook listener failed", error);
                }
            }
        });
    }

    private void notifyCallAdded(HookRecord record) {
        mainHandler.post(() -> {
            for (Listener listener : listeners) {
                try {
                    listener.onCallAdded(record);
                } catch (Throwable error) {
                    Log.w(TAG, "call listener failed", error);
                }
            }
        });
    }
}
