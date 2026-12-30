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
package xin.micro.blackbox.server.link;

import android.os.RemoteException;
import android.util.Log;

import androidx.annotation.Keep;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ServiceManager;

/**
 * 把 native link 注册表（{@code link_service.cpp}）暴露成一个 Binder 服务。
 *
 * <p>为什么要这一层：注册表在 :black 进程的 native 里，而 app 主进程是另一个 APK
 * 进程，既没有 native 句柄也不该直接加载 libbmlink。通过
 * {@link xin.micro.blackbox.share.ServicesNames#LINK_MANAGER} 注册到
 * {@link ServiceManager} 之后，app 侧用 {@code BindProvider} + {@code VM} 调用就能
 * 拿到句柄，远程查询已注册进程、发自杀请求、下发隐藏 so 列表。
 *
 * <p>所有方法都是「尽力而为」：link 不可用时返回空/0，不抛异常。
 */
@Keep
public class BLinkManagerService extends ILinkManager.Stub implements ISystemService {

    public static final String TAG = "BLinkManager";

    /**
     * {@link #getClients()} 每个字段的位置，和 native 侧拼串的顺序一致。
     */
    public static final int FIELD_PID = 0;
    public static final int FIELD_VPID = 1;
    public static final int FIELD_PARENT_VPID = 2;
    public static final int FIELD_VUID = 3;
    public static final int FIELD_USER_ID = 4;
    public static final int FIELD_PACKAGE_NAME = 5;
    public static final int FIELD_PROCESS_NAME = 6;

    private static final BLinkManagerService service = new BLinkManagerService();

    private BLinkManagerService() {
    }

    public static BLinkManagerService get() {
        return service;
    }

    @Override
    public void systemReady() {
        // socket 监听已经在 LinkEncapsulation.init() 里建好了（BlackBoxCore 调用）。
        // 这里只需要确保它真的起来了；重复调用是幂等的。
        LinkEncapsulation.init();
    }

    @Override
    public String[] getClients() throws RemoteException {
        List<String> rows = LinkEncapsulation.getClientSnapshot();
        if (rows == null || rows.isEmpty()) {
            return new String[0];
        }
        return rows.toArray(new String[0]);
    }

    @Override
    public int getClientCount() throws RemoteException {
        return LinkEncapsulation.getClientCount();
    }

    @Override
    public int quit(int pid) throws RemoteException {
        if (pid == 0) {
            // 0 在 native 侧表示广播；这里刻意用单独的 quitAll 表达，避免调用方
            // 误把 0 当成「pid 未知」。
            return 0;
        }
        return LinkEncapsulation.quit(pid);
    }

    @Override
    public int quitAll() throws RemoteException {
        return LinkEncapsulation.quitAll();
    }

    @Override
    public int setHiddenLibraries(String[] libraries) throws RemoteException {
        if (libraries == null) {
            return 0;
        }
        List<String> list = new ArrayList<>(libraries.length);
        Collections.addAll(list, libraries);
        return LinkEncapsulation.setHiddenLibraries(list);
    }

    @Override
    public byte[] invokeClient(int pid, int functionId, byte[] payload) throws RemoteException {
        try {
            return LinkEncapsulation.invokeClient(pid, functionId, payload);
        } catch (Throwable e) {
            Log.w(TAG, "invokeClient failed for pid " + pid, e);
            return null;
        }
    }
}
