package xin.micro.blackbox.client;

import java.util.Locale;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Milk on 4/1/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */

/**
 * 用来格式化名字的...
 * 用于进程名
 */
public class StubManifest {
    /**
     * 虚拟应用主进程可用的 vpid 槽位数：{@code 0 .. FREE_COUNT-1}。
     *
     * <p>每个槽位对应一组 stub 组件（{@code :pN} 进程名、{@code stub_content_provider_N}
     * 等），所以它是「同时能跑多少个虚拟应用主进程」的上限。
     */
    public static final int FREE_COUNT = 100;

    /**
     * 子孙进程的 vpid 起点。
     *
     * <p>虚拟应用 fork / exec 出来的进程（{@code sh}、{@code ls}、子线程进程……）不占
     * stub 槽位：它们没有 stub 组件，只需要一个在进程表里唯一的编号。因此单开一个池子，
     * 从 100 起向上分配，永远不与 {@code 0 .. FREE_COUNT-1} 冲突。
     */
    public static final int CHILD_VPID_START = FREE_COUNT;

    public static boolean isStub(String msg) {
        return getBindProvider().equals(msg) || msg.contains("stub_content_provider_");
    }

    public static String getBindProvider() {
        return ProcessCore.getInstance().getHostPackageName() + ".blackbox.BindProvider";
    }

    public static String getStubAuthorities(int index) {
        return String.format(Locale.CHINA, "%s.stub_content_provider_%d", ProcessCore.getInstance().getHostPackageName(), index);
    }

    public static String getStubActivity(int index) {
        return String.format(Locale.CHINA, "xin.micro.blackbox.client.stub.StubActivity$P%d", index);
    }

    public static String getStubService(int index) {
        return String.format(Locale.CHINA, "xin.micro.blackbox.client.stub.StubService$P%d", index);
    }

    public static String getStubJobService(int index) {
        return String.format(Locale.CHINA, "xin.micro.blackbox.client.stub.StubJobService$P%d", index);
    }

    public static String getStubFileProvider() {
        return ProcessCore.getInstance().getHostPackageName() + ".blackbox.FileProvider";
    }

    public static String getStubReceiver() {
        return ProcessCore.getInstance().getHostPackageName() + ".stub_receiver";
    }

    public static String getProcessName(int vpid) {
        return ProcessCore.getInstance().getHostPackageName() + ":p" + vpid;
    }
}
