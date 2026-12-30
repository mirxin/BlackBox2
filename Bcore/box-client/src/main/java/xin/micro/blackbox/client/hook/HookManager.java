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
package xin.micro.blackbox.client.hook;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.binder.NativeBinderInterceptors;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.system.LockSettingsStub;
import xin.micro.blackbox.client.hook.proxies.system.SystemUpdateStub;
import xin.micro.blackbox.client.hook.proxies.system.WifiScannerStub;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** Hook 初始化入口：第一步装 native binder 拦截并登记全部描述符，之后只装非 reflect.Proxy 的注入器。 */
public class HookManager {
    public static final String TAG = "HookManager";

    private static final HookManager hookManager = new HookManager();

    // 只放非 Binder 代理注入器；proxies/ 的服务走 NativeBinderInterceptors 登记。
    private final Map<Class<?>, IInjectHook> injectors = new HashMap<>();

    public static HookManager get() {
        return hookManager;
    }

    public void init() {
        // 顺序语义：内部先 native attach/装 inline hook 再下发描述符，且自行吞异常。
        NativeBinderInterceptors.install();

        addInjector(new HCallbackStub());
        addInjector(AppInstrumentation.get());
        addInjector(new PermissionCacheCompat());

        // 服务缺失兜底：往 sCache 塞真实 Binder 子类（不是 reflect.Proxy）。
        if (BuildCompat.isN()) {
            addInjector(new WifiScannerStub());
        }
        if (BuildCompat.isPie()) {
            addInjector(new SystemUpdateStub());
            addInjector(new LockSettingsStub());
        }
        injectAll();
    }

    public void checkEnv(Class<?> clazz) {
        IInjectHook iInjectHook = injectors.get(clazz);
        if (iInjectHook != null && iInjectHook.isBadEnv()) {
            Log.d(TAG, "checkEnv: " + clazz.getSimpleName() + " is bad env");
            iInjectHook.injectHook();
        }
    }

    void addInjector(IInjectHook injectHook) {
        injectors.put(injectHook.getClass(), injectHook);
    }

    void injectAll() {
        for (IInjectHook value : injectors.values()) {
            try {
                value.injectHook();
                if (value.isBadEnv()) {
                    Log.e(TAG, "injectAll: " + value.getClass().getSimpleName() + " is bad env");
                }
            } catch (Throwable t) {
                // 单个注入器失败不得中断其余注入。
                Log.e(TAG, "injectHook failed: " + value.getClass().getSimpleName(), t);
            }
        }
    }
}
