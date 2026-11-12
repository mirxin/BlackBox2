package xin.micro.blackbox.entity;

import android.os.Parcel;
import android.os.Parcelable;


/**
 * Created by Milk on 4/1/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>一个虚拟进程的完整身份。字段只保留「服务端分配、客户端无法自己算出来」的那些：
 *
 * <ul>
 *   <li>{@link #vpid}：本进程自己的虚拟进程号。虚拟应用本身的 vpid 来自 stub 槽位
 *       （{@code 0 .. StubManifest.FREE_COUNT-1}）；被 exec 出来的子孙进程由服务端
 *       从子进程池（{@code >= StubManifest.CHILD_VPID_START}）分配。</li>
 *   <li>{@link #parentVpid}：父进程的 vpid。虚拟应用本身没有父进程，值为 -1。</li>
 *   <li>{@link #vuid}：虚拟 uid（{@code userId * 100000 + 访客 appId}）。</li>
 *   <li>{@link #userId}：Android 用户 id。</li>
 * </ul>
 *
 * <p>刻意不再有 {@code uid} / {@code baseVuid}：前者与 {@link #vuid} 在虚拟进程里恒等
 * （进程真身就以宿主 uid 运行，{@code Process.myUid()} 才是真实 uid），后者是宿主 appId，
 * 客户端用 {@code BUserHandle.getAppId(Process.myUid())} 就能算出来。也不再有
 * {@code token}：它是宿主侧的 {@code ProcessRecord}，客户端从来只把它当不透明 binder
 * 存着、一次都没读过。
 */
public class ClientConfig implements Parcelable {
    public String packageName;
    public String processName;
    public int vpid;
    public int parentVpid = -1;
    public int vuid;
    public int userId;

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeString(this.packageName);
        dest.writeString(this.processName);
        dest.writeInt(this.vpid);
        dest.writeInt(this.parentVpid);
        dest.writeInt(this.vuid);
        dest.writeInt(this.userId);
    }

    public ClientConfig() {
    }

    protected ClientConfig(Parcel in) {
        this.packageName = in.readString();
        this.processName = in.readString();
        this.vpid = in.readInt();
        this.parentVpid = in.readInt();
        this.vuid = in.readInt();
        this.userId = in.readInt();
    }

    public static final Parcelable.Creator<ClientConfig> CREATOR = new Parcelable.Creator<ClientConfig>() {
        @Override
        public ClientConfig createFromParcel(Parcel source) {
            return new ClientConfig(source);
        }

        @Override
        public ClientConfig[] newArray(int size) {
            return new ClientConfig[size];
        }
    };
}
