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
import xin.micro.blackbox.client.VMCore;
import xin.micro.blackbox.entity.ClientConfig;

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
        if (this == o) return true;
        if (o == null || getClass() != o.getClass()) return false;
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
        return Arrays.hashCode(new Object[]{processName, pid, vuid, vpid, uid, pid, userId});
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
//            VActivityManagerService.get().beforeProcessKilled(this);
            // 先广播“自杀指令”：让本进程及其全部子进程在进程内触发空指针写 ->
            // native crash（SIGSEGV）。对普通 Process.killProcess() 打不死的顽固进程、
            // 以及 ACE 之类框架自己拉起的守护子进程同样有效，因为这些进程内部都已经
            // 被注入 libvmpreload.so，收到信号后是自己杀自己，不受 kill 白名单影响。
            // native 侧随后还会做一次延迟 SIGKILL 兜底，没崩掉的进程同样会被收走。
            final int delivered = broadcastQuitCrash();
            // 广播完全没投出去（vmcore 未加载 / 找不到目标）时，退化为常规 kill。
            // 投递成功时**不**立刻 killProcess：立刻 SIGKILL 会抢在实时信号处理者之前，
            // 进程就不是以崩溃收场了，拿不到 tombstone / ApplicationExitInfo 的崩溃死因。
            if (delivered <= 0) {
                try {
                    Process.killProcess(pid);
                } catch (Throwable e) {
                    e.printStackTrace();
                }
            }
        }
    }

    /**
     * 通过 libvmpreload.so 的终止广播通道，把“立即自杀”（触发空指针 -> native crash）的
     * 指令投递给当前进程及其全部后代进程；fire-and-forget，不阻塞、不抛异常。
     *
     * @return 成功投递的进程数；0 表示广播不可用（例如当前进程没有加载 vmcore）
     */
    private int broadcastQuitCrash() {
        try {
            return VMCore.broadcastQuit(pid);
        } catch (Throwable e) {
            // 广播只是“更好的终止方式”，失败不应该影响调用方原有的终止流程。
            e.printStackTrace();
            return 0;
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
