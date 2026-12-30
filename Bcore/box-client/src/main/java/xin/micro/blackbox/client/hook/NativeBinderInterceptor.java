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

import android.os.Parcel;

/** native binder 拦截的 Java 入口：binder_java.c 反射调用 onTransact；异常必须内部消化，返回 NOT_HANDLED 则原样转发。 */
public final class NativeBinderInterceptor {
    public static final int NOT_HANDLED = 0;

    public static final int HANDLED = 1;

    private NativeBinderInterceptor() {
    }

    // 签名须与 binder_java.c 缓存的 methodID 一致：(String,int,Parcel,Parcel,int)int。
    public static int onTransact(String descriptor, int code, Parcel data, Parcel reply,
                                 int argsOffset) {
        if (descriptor == null || data == null) {
            return NOT_HANDLED;
        }
        final NativeBinderRegistry.Interface target = NativeBinderRegistry.find(descriptor);
        if (target == null) {
            return NOT_HANDLED;
        }
        return target.dispatch(code, data, reply, argsOffset);
    }

}
