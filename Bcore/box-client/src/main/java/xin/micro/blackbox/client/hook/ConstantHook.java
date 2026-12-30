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

/** 固定返回 result 的 hook；interceptNull 即 returnsNullResult()。 */
public final class ConstantHook extends BinderMethodHook {
    private final Object result;
    private final boolean interceptNull;

    public ConstantHook(Object result) {
        this(result, false);
    }

    public ConstantHook(Object result, boolean interceptNull) {
        this.result = result;
        this.interceptNull = interceptNull;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        return result;
    }

    @Override
    protected boolean returnsNullResult() {
        return interceptNull;
    }
}
