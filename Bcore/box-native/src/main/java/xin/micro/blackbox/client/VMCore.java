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
package xin.micro.blackbox.client;

import android.util.Log;

public class VMCore {
    public static final String TAG = "VMCoreJava";

    private static volatile boolean loaded = false;

    public static synchronized void load() {
        if (loaded) {
            return;
        }
        try {
            System.loadLibrary("vmcore");
            native_initPreload();
            loaded = true;
            Log.i(TAG, "vmcore library loaded successfully");
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to load vmcore library", e);
            throw e;
        }
    }

    // JNI names are matched by vmcore.c Java_* exports; do not rename native_* methods.
    public static native void native_setVpid(int vpid);

    public static native void native_initPreload();

    public static native void native_initIoRedirect();

    public static native void native_fakeBuild();

    public static native boolean native_initBinderInterceptor();

    public static native boolean native_registerBinderInterface(String descriptor);

    public static native long[] native_binderStats();

    public static boolean isLoaded() {
        return loaded;
    }
}
