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

/**
 * 插件事件。参数约定（{@code onEvent(PluginEvent, Object...)} 的 {@code args}）：
 *
 * <pre>
 * ON_MAIN_PROCESS_INIT        (Context hostContext)
 * ON_SERVICE_INIT             (Context selfContext)
 * ON_CLIENT_INIT              (ClientConfig clientConfig)
 * ON_CLIENT_BIND_APPLICATION  (String packageName, String processName)
 * BEFORE_APPLICATION_CREATE   (String packageName, String processName,
 *                              ClassLoader guestClassLoader, ApplicationInfo appInfo)
 * AFTER_APPLICATION_CREATE    (String packageName, String processName, Application application)
 * </pre>
 *
 * <p>插件必须对参数做防御性判断（{@code args.length}、{@code instanceof}）：事件是
 * 广播给所有插件的，将来新增事件/参数时不会逐个插件改签名。</p>
 */
public enum PluginEvent {
    /**
     * 宿主主进程初始化完成（插件在主进程的入口 onLoad 之后立刻派发）。
     *
     * <p>主进程是唯一有 UI 的进程，插件的管理界面、配置读写都在这里做。</p>
     */
    ON_MAIN_PROCESS_INIT,
    /**
     * 服务进程（{@code :black}）初始化完成。
     */
    ON_SERVICE_INIT,
    /** 虚拟应用客户端初始化（{@code BClient} 拿到 ClientConfig 之后）。 */
    ON_CLIENT_INIT,
    /** 虚拟应用绑定开始（{@code BClient#bindApplication} 第一行）。 */
    ON_CLIENT_BIND_APPLICATION,
    /**
     * 访客 {@code Application} 创建<b>之前</b>，已拿到访客 ClassLoader 与 ApplicationInfo。
     *
     * <p>这是 Xposed 类框架装载模块的唯一正确时机：模块的 {@code handleLoadPackage}
     * 常常直接 hook 访客的 Application / 首个 Activity，晚于 {@code makeApplication}
     * 就会错过 {@code attachBaseContext}。</p>
     */
    BEFORE_APPLICATION_CREATE,
    /** 访客 {@code Application} 创建完成。 */
    AFTER_APPLICATION_CREATE
}
