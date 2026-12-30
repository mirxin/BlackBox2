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
 * 插件入口接口。
 *
 * <p>一个插件 zip 里最多可以声明三个入口类（见 {@link PluginDescriptor}）：
 * {@code clientEntryClass}（虚拟应用进程）、{@code mainEntryClass}（宿主主进程）、
 * {@code serviceEntryClass}（服务进程 {@code :black}）。宿主按<b>当前进程类型</b>
 * 只实例化对应的那一个 —— 三个字段都可空，至少一个非空。</p>
 *
 * <p>入口类必须有无参公有构造方法，并且 {@code onLoad} 返回 {@code false} 时宿主会
 * 认为「本进程不需要这个插件」并安静跳过（不会打错误日志）。</p>
 *
 * <p><b>不要</b>在入口类里做重活：{@code onLoad} 跑在进程启动的关键路径上，它抛异常
 * 会被宿主捕获并卸载整个插件。</p>
 */
public interface BlackBoxPlugin {

    /**
     * 本进程内的插件初始化。
     *
     * @param api 本进程的插件 API（插件 id、解包目录、当前进程类型、宿主 Context …）
     * @return {@code true} 表示初始化成功并接收后续事件；{@code false} 表示本进程
     *        不需要该插件（不记录为已加载）
     */
    boolean onLoad(PluginApi api);

    /**
     * 接收宿主事件。默认空实现。
     *
     * <p>在 {@link #onLoad(PluginApi)} 返回 {@code true} 之后才会被调用；参数约定见
     * {@link PluginEvent}。事件回调里抛出的异常会被宿主吞掉并记日志，不会影响宿主。</p>
     */
    default void onEvent(PluginEvent event, Object... args) {
    }
}
