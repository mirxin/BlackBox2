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

import android.content.Context;

import java.io.File;
import java.util.List;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * 传给插件入口的 API 门面（{@link BlackBoxPlugin#onLoad(PluginApi)}）。
 *
 * <p>插件与宿主唯一的耦合就是这个类 + {@link BlackBoxPlugin} + {@link PluginEvent}：它们
 * 都在 {@code box-share} 里，所以插件在<b>任何进程</b>（主进程 / 虚拟应用 / 服务进程）
 * 拿到的都是同一个类型，不需要按进程分别编译。</p>
 *
 * <p>本类是<b>实例</b>（不是静态工具）：每个插件、每个进程各一份。注意插件对象本身也
 * 是按进程隔离的 —— 主进程里加载的插件实例与虚拟应用进程里的是两个不同对象。</p>
 */
public final class PluginApi {

    private final PluginDescriptor descriptor;
    private final File pluginDir;
    private final Context hostContext;
    private final ProcessType processType;

    PluginApi(PluginDescriptor descriptor, File pluginDir, Context hostContext,
              ProcessType processType) {
        this.descriptor = descriptor;
        this.pluginDir = pluginDir;
        this.hostContext = hostContext;
        this.processType = processType;
    }

    /** 插件 id（同时是 zip 文件名、解包目录名）。 */
    public String getPluginId() {
        return descriptor.id;
    }

    /**
     * 本插件的解包目录（{@code <virtual>/cache/<id>/}）。
     *
     * <p>插件若要落盘自己的配置，<b>不要</b>直接往这里写：这个目录在每次插件升级时会被
     * 整个删掉重建。请用 {@link #getPluginDataDir()}。</p>
     */
    public File getPluginDir() {
        return pluginDir;
    }

    /**
     * 插件私有的持久化目录（{@code <virtual>/cache/plugin-data/<id>/}），插件升级不会清掉。
     */
    public File getPluginDataDir() {
        return PluginManager.getPluginDataDir(descriptor.id);
    }

    /**
     * 虚拟树根（{@code <data>/virtual}）。插件要访问虚拟应用目录
     * （例如 {@code data/user/<id>/<pkg>/shared_prefs}）时用这个，不要自己拼路径。
     */
    public File getVirtualRoot() {
        return BEnvironmentX.getVirtualRoot();
    }

    /** 当前进程的宿主 Context（主进程是 Application，虚拟进程里是宿主侧 Context）。 */
    public Context getHostContext() {
        return hostContext;
    }

    /** 当前插件运行在哪种进程里。 */
    public ProcessType getProcessType() {
        return processType;
    }

    public boolean isMainProcess() {
        return processType == ProcessType.Main;
    }

    public boolean isClientProcess() {
        return processType == ProcessType.BAppClient;
    }

    public boolean isServerProcess() {
        return processType == ProcessType.Server;
    }

    /** 宿主包名（虚拟应用进程里也返回宿主包名，不是访客包名）。 */
    public String getHostPackageName() {
        return ProcessCore.getInstance().getHostPackageName();
    }

    /** 本插件的元数据。 */
    public PluginDescriptor getDescriptor() {
        return descriptor;
    }

    /**
     * 注册一块插件界面。只在主进程有效（其它进程没有 UI），其余情况返回 {@code false}。
     *
     * @param page 界面工厂；宿主在用户点击插件条目时调用 {@link PluginUiPage#createView}
     */
    public boolean registerUi(PluginUiPage page) {
        if (!isMainProcess() || page == null) {
            return false;
        }
        return PluginManager.registerUiPage(descriptor.id, page);
    }

    /** 主进程里已注册的插件界面（宿主 UI 用来枚举）。 */
    public static List<PluginUiPage> getRegisteredUiPages() {
        return PluginManager.getUiPages();
    }
}
