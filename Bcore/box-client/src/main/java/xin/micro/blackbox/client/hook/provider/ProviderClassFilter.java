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

import xin.micro.blackbox.client.config.DeviceConfig;

public final class ProviderClassFilter {

    private static final String[] ANTI_DETECT_PATTERNS = {
            "hades", "ztuni",
            "securityguard", "avdetector",
            "virtualdetect", "sandboxdetect", "emulatordetect",
            "fridadetect", "hookdetect", "xposeddetect", "magiskdetect",
    };

    private static final String[] PROBLEMATIC_PREFIXES = {
            "org.robolectric",
            "kotlinx.coroutines.test",
            "TestMainDispatcherFactory",
            "com.mediatek.perfservice",
            "com.mediatek.powerhalmgr",
            "PerfServiceWrapper",
            "PowerHalMgrFactory",
    };

    private ProviderClassFilter() {
    }

    // Anti-sandbox detector providers that kill the process when instantiated.
    public static boolean isAntiDetectProvider(String className) {
        if (className == null || className.isEmpty()
                || !DeviceConfig.get().skipAntiDetectProviders) {
            return false;
        }
        String lower = className.toLowerCase();
        for (String pattern : ANTI_DETECT_PATTERNS) {
            if (lower.contains(pattern)) {
                return true;
            }
        }
        return false;
    }

    public static boolean isProblematicClass(String className) {
        if (className == null || className.isEmpty()
                || !DeviceConfig.get().blockProblematicClasses) {
            return false;
        }
        for (String prefix : PROBLEMATIC_PREFIXES) {
            if (className.contains(prefix)) {
                return true;
            }
        }
        return false;
    }
}
