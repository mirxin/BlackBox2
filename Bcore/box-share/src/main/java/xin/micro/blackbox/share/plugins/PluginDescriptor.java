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
 * 一个插件 zip 的元数据（{@code boxplugin.json}）+ 启用状态。
 *
 * <p>字段含义与 {@link PluginManager#readDescriptor} 的校验一一对应；本类只做数据承载，
 * 不做 IO。</p>
 */
public final class PluginDescriptor {
    public final int apiVersion;
    public final String id;
    public final String name;
    public final String description;
    public final int versionCode;
    public final String dex;
    /**
     * 虚拟应用进程（{@code ProcessType.BAppClient}）的入口类，可为 {@code null}。
     */
    public final String clientEntryClass;
    /**
     * 宿主主进程（{@code ProcessType.Main}）的入口类，可为 {@code null}。
     *
     * <p>主进程是唯一有 UI 的进程，插件要注册管理界面就只能挂在这里。</p>
     */
    public final String mainEntryClass;
    /**
     * 服务进程（{@code ProcessType.Server}，即 {@code :black}）的入口类，可为 {@code null}。
     */
    public final String serviceEntryClass;
    /**
     * 插件是否启用。
     *
     * <p>禁用不修改 zip 内容，只把文件名从 {@code <id>.zip} 改成 {@code <id>.zip.disable}
     * （见 {@code PluginManager#DISABLED_SUFFIX}），所以启用状态只能由文件名推导，
     * 无法从 {@code boxplugin.json} 里读到。</p>
     */
    public final boolean enabled;

    PluginDescriptor(int apiVersion, String id, String name, String description, int versionCode,
                     String dex, String clientEntryClass, String mainEntryClass,
                     String serviceEntryClass, boolean enabled) {
        this.apiVersion = apiVersion;
        this.id = id;
        this.name = name;
        this.description = description;
        this.versionCode = versionCode;
        this.dex = dex;
        this.clientEntryClass = clientEntryClass;
        this.mainEntryClass = mainEntryClass;
        this.serviceEntryClass = serviceEntryClass;
        this.enabled = enabled;
    }

    /**
     * 当前进程类型对应的入口类；该进程没有声明入口时返回 {@code null}
     * （这是合法状态：插件可能只做虚拟进程里的事）。
     */
    public String getEntryClass(xin.micro.blackbox.share.model.ProcessType type) {
        if (type == null) {
            return null;
        }
        switch (type) {
            case Main:
                return mainEntryClass;
            case Server:
                return serviceEntryClass;
            case BAppClient:
            default:
                return clientEntryClass;
        }
    }

    /** 是否声明了任何一个入口（理论上恒为 true，见 PluginManager 的校验）。 */
    public boolean hasAnyEntry() {
        return clientEntryClass != null || mainEntryClass != null || serviceEntryClass != null;
    }

    /** 可读的入口摘要，例如 {@code client+main}，用于 UI / 日志。 */
    public String describeEntries() {
        StringBuilder builder = new StringBuilder();
        if (clientEntryClass != null) {
            builder.append("client");
        }
        if (mainEntryClass != null) {
            if (builder.length() > 0) {
                builder.append('+');
            }
            builder.append("main");
        }
        if (serviceEntryClass != null) {
            if (builder.length() > 0) {
                builder.append('+');
            }
            builder.append("service");
        }
        return builder.length() == 0 ? "none" : builder.toString();
    }

    @Override
    public String toString() {
        return "PluginDescriptor{id=" + id + ", versionCode=" + versionCode
                + ", entries=" + describeEntries() + ", enabled=" + enabled + '}';
    }
}
