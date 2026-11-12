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
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.server.link.LinkNative;

public class ProcessRecord extends Binder implements Parcelable {
    public final ApplicationInfo info;
    final public String processName;
    public IBClient client;
    public IInterface appThread;
    public int pid;
    public int uid;
    public int vuid;
    public int vpid;
    public int callingVUid;
    public int userId;
    public int baseVUid;

    public ConditionVariable initLock = new ConditionVariable();
    /**
     * 是否有人正在初始化这条记录（已登记、正在等访客 attach）。
     *
     * <p>必须和 {@link #initLock} 配对使用：只有它为 true 时等 {@link #initLock} 才有
     * 意义。记录可能因为初始化方崩溃 / 上层放弃而停在"已登记但 client 永远为 null"
     * 的状态，那种陈旧记录不能让人一直等下去（见 BProcessManager 的接管分支）。</p>
     */
    public volatile boolean initializing;

    public ProcessRecord(ApplicationInfo info, String processName, int vuid, int vpid, int callingVUid) {
        this.info = info;
        this.vuid = vuid;
        this.vpid = vpid;
        this.userId = 0;
        this.callingVUid = callingVUid;
        this.processName = processName;
    }

    public int getCallingVUid() {
        return callingVUid;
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
                uid == that.uid &&
                userId == that.userId &&
                baseVUid == that.baseVUid &&
                TextUtils.equals(processName, that.processName);
    }

    @Override
    public int hashCode() {
        return Arrays.hashCode(new Object[] { processName, pid, vuid, vpid, uid, pid, userId });
    }

    public String getProviderAuthority() {
        return StubManifest.getStubAuthorities(vpid);
    }

    public ClientConfig getClientConfig() {
        ClientConfig config = new ClientConfig();
        config.packageName = info.packageName;
        config.processName = processName;
        config.vpid = vpid;
        config.vuid = vuid;
        config.uid = uid;
        config.userId = userId;
        config.token = this;
        config.baseVUid = baseVUid;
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
        dest.writeInt(this.uid);
        dest.writeInt(this.callingVUid);
        dest.writeInt(this.userId);
        dest.writeInt(this.baseVUid);
    }

    protected ProcessRecord(Parcel in) {
        this.info = in.readParcelable(ApplicationInfo.class.getClassLoader());
        this.processName = in.readString();
        this.pid = in.readInt();
        this.vuid = in.readInt();
        this.vpid = in.readInt();
        this.uid = in.readInt();
        this.callingVUid = in.readInt();
        this.userId = in.readInt();
        this.baseVUid = in.readInt();
    }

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
}
