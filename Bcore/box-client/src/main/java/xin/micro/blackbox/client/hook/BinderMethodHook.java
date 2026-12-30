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

/** native binder 拦截的唯一 hook 基类；无 afterHook（before 返回 null 且 returnsNullResult()==false 表示不拦截）。 */
public abstract class BinderMethodHook {
    // 非 null 即截断并作为返回值；null 默认交 native 原样转发。
    protected Object beforeHook(Object[] args) {
        return null;
    }

    // true 让 beforeHook 的 null 也表示「已截断」（void 截断型必须 true）。
    protected boolean returnsNullResult() {
        return false;
    }

    // false 时 dispatch 直接不认领该事务。
    protected boolean isEnable() {
        return true;
    }
}
