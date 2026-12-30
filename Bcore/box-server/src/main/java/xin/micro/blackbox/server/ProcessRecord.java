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
package xin.micro.blackbox.server;

import android.content.pm.ApplicationInfo;
import android.os.Binder;
import android.os.ConditionVariable;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.Process;
import android.text.TextUtils;

import java.util.Arrays;

import xin.micro.blackbox.client.IBClient;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.server.link.LinkNative;
import xin.micro.blackbox.share.StubManifest;

/**
 * 一条虚拟进程记录。字段只有四个身份值：
 *
 * <ul>
 *   <li>{@link #vuid}：虚拟 uid（{@code userId * 100000 + 访客 appId}），本表的第一个索引键；</li>
 *   <li>{@link #vpid}：虚拟进程号。虚拟应用本身占 {@code 0 .. StubManifest.FREE_COUNT-1}
 *       的 stub 槽位；它 fork / exec 出来的子孙进程从
 *       {@code StubManifest.CHILD_VPID_START} 起分配；</li>
 *   <li>{@link #parentVpid}：父进程的 vpid，虚拟应用本身为 -1；</li>
 *   <li>{@link #userId}：Android 用户 id。</li>
 * </ul>
 *
 * <p>这里刻意没有 {@code uid}：虚拟进程的真身就是以宿主 uid 运行的，进程侧要真实 uid 直接
 * 取 {@code Process.myUid()}，服务侧要知道宿主 appId 用
 * {@code BUserHandle.getAppId(info.uid)} 现算。以前那个与 {@link #vuid} 恒等的 {@code uid}
 * 字段、以及重复保存宿主 appId 的 {@code baseVuid} 字段都已删除。
 */
public class ProcessRecord extends Binder implements Parcelable {
    public static final Creator<ProcessRecord> CREATOR = new Creator<ProcessRecord>() {
        @Override
        public ProcessRecord createFromParcel(Parcel source) {
            return new ProcessRecord(source);
        }

        @Override
        public ProcessRecord[] newArray(int size) {
            return new ProcessRecord[size];
        }
    };
    public final ApplicationInfo info;
    final public String processName;
    public IBClient client;
    public IInterface appThread;
    public int pid;
    public int vuid;
    public int vpid;
    public int parentVpid = -1;
    public int callingVuid;
    public int userId;
    public ConditionVariable initLock = new ConditionVariable();
    /**
     * 是否有人正在初始化这条记录（已登记、正在等访客 attach）。
     *
     * <p>必须和 {@link #initLock} 配对使用：只有它为 true 时等 {@link #initLock} 才有
     * 意义。记录可能因为初始化方崩溃 / 上层放弃而停在"已登记但 client 永远为 null"
     * 的状态，那种陈旧记录不能让人一直等下去（见 BProcessManager 的接管分支）。</p>
     */
    public volatile boolean initializing;

    public ProcessRecord(ApplicationInfo info, String processName, int vuid, int vpid, int callingVuid) {
        this.info = info;
        this.vuid = vuid;
        this.vpid = vpid;
        this.userId = 0;
        this.callingVuid = callingVuid;
        this.processName = processName;
    }

    protected ProcessRecord(Parcel in) {
        this.info = in.readParcelable(ApplicationInfo.class.getClassLoader());
        this.processName = in.readString();
        this.pid = in.readInt();
        this.vuid = in.readInt();
        this.vpid = in.readInt();
        this.parentVpid = in.readInt();
        this.callingVuid = in.readInt();
        this.userId = in.readInt();
    }

    public int getCallingVuid() {
        return callingVuid;
    }

    /**
     * 这条记录是不是宿主直接拉起的虚拟应用主进程（而不是它派生出来的子孙进程）。
     */
    public boolean isGuestRoot() {
        return parentVpid < 0;
    }

    @Override
    public boolean equals(Object o) {
        if (this == o)
            return true;
        if (o == null || getClass() != o.getClass())
            return false;
        ProcessRecord that = (ProcessRecord) o;
        return pid == that.pid &&
                vuid == that.vuid &&
                vpid == that.vpid &&
                parentVpid == that.parentVpid &&
                userId == that.userId &&
                TextUtils.equals(processName, that.processName);
    }

    @Override
    public int hashCode() {
        return Arrays.hashCode(new Object[]{processName, pid, vuid, vpid, parentVpid, userId});
    }

    public String getProviderAuthority() {
        return StubManifest.getStubAuthorities(vpid);
    }

    public ClientConfig getClientConfig() {
        ClientConfig config = new ClientConfig();
        config.packageName = info.packageName;
        config.processName = processName;
        config.vpid = vpid;
        config.parentVpid = parentVpid;
        config.vuid = vuid;
        config.userId = userId;
        return config;
    }

    public void kill() {
        if (pid > 0) {
            // 优先走 native link 的自杀通道：进程自己退出，不依赖宿主的 kill 权限，
            // 也不会被虚拟 AMS 拦下（exec 出来的 ls / sh 也能收到，因为它们同样注册
            // 在案）。只有没有注册记录时才退回直杀。
            if (LinkNative.isLoaded() && LinkNative.quit(pid) > 0) {
                return;
            }
            try {
                Process.killProcess(pid);
            } catch (Throwable e) {
                e.printStackTrace();
            }
        }
    }

    public String getPackageName() {
        return info.packageName;
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeParcelable(this.info, flags);
        dest.writeString(this.processName);
        dest.writeInt(this.pid);
        dest.writeInt(this.vuid);
        dest.writeInt(this.vpid);
        dest.writeInt(this.parentVpid);
        dest.writeInt(this.callingVuid);
        dest.writeInt(this.userId);
    }
}
