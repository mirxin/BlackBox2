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
package xin.micro.blackbox.share.plugins;

import android.app.Activity;
import android.content.Context;
import android.view.View;

/**
 * 插件注册给宿主的一块界面。
 *
 * <p>插件 zip 里只有 {@code classes.dex}，没有资源、没有 Activity 清单项，因此插件 UI 必须
 * <b>纯代码构建</b>：{@link #createView(Activity)} 返回任意 {@link View}，宿主把它放进一个
 * 通用的承载 Activity（app 模块的 {@code PluginUiActivity}）里显示。</p>
 *
 * <p>插件页面需要的宿主能力（选文件、Toast）都通过 {@link PluginHost} 拿：宿主用的是
 * androidx 的 {@code ActivityResultLauncher}，不依赖已废弃的
 * {@code startActivityForResult} 回调，插件侧也就不必关心各种 AppCompat 版本的差异。</p>
 *
 * <p>只在<b>主进程</b>注册才有意义：虚拟应用进程没有 UI。</p>
 */
public interface PluginUiPage {

    /** 入口标题（宿主列表 / 宿主 Activity 标题栏里显示的名字）。 */
    CharSequence getTitle(Context context);

    /** 构建界面根 View。每次打开都会调用一次，不要复用 View 实例。 */
    View createView(Activity activity);

    /**
     * 宿主把界面挂上之后回调，插件在这里保存 {@link PluginHost} 供后续使用。
     * 默认空实现（不需要宿主能力的页面可以不管）。
     */
    default void onAttachHost(PluginHost host) {
    }
}
