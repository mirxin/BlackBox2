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

/** 改写第一个包名参数后 callQuietly 问真实服务，失败吞成 null；必须截断以防转发访客身份参数。 */
public final class ReplaceFirstPkgHook extends BinderMethodHook {
    private final String service;
    private final String method;

    public ReplaceFirstPkgHook(String service, String method) {
        this.service = service;
        this.method = method;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        MethodParameterUtils.replaceFirstAppPkg(args);
        return NativeCalls.callQuietly(service, method, args);
    }

    @Override
    protected boolean returnsNullResult() {
        return true;
    }
}
