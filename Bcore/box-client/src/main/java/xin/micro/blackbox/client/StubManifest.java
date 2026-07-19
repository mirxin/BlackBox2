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
    public static final int FREE_COUNT = 100;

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
