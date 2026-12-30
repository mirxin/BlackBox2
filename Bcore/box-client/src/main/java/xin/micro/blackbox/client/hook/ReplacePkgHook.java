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

import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** 仅当真的改写了包名才认领（callQuietly 问真实服务）；未改写返回 null 让 native 转发。 */
public final class ReplacePkgHook extends BinderMethodHook {
    // mode: FIRST=第一个装着的包名, LAST=最后一个 String。
    public static final int FIRST = 1;

    public static final int LAST = 2;

    private final String service;
    private final String methodName;
    private final int mode;
    // beforeHook/returnsNullResult 在 native 分发里同线程调用。
    private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

    public ReplacePkgHook(String service, String methodName, int mode) {
        this.service = service;
        this.methodName = methodName;
        this.mode = mode;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        intercepted.remove();
        final boolean rewritten = mode == FIRST
                ? MethodParameterUtils.replaceFirstAppPkg(args) != null
                : MethodParameterUtils.replaceLastAppPkg(args) != null;
        if (!rewritten) {
            return null;
        }
        final Object result = NativeCalls.callQuietly(service, methodName, args);
        if (result == null) {
            intercepted.set(Boolean.TRUE);
        }
        return result;
    }

    @Override
    protected boolean returnsNullResult() {
        final Boolean hit = intercepted.get();
        intercepted.remove();
        return Boolean.TRUE.equals(hit);
    }
}
