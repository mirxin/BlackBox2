package xin.micro.blackbox.client.hook;

import android.app.Application;
import android.content.Context;

/**
 * Created by Milk on 5/5/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class AppLifecycleCallback {
    /**
     * 我或是有些许看不懂这个类
     * MainProc(AppCore)会设置callback
     * 他的event call会在Client中被调用
     * 但是client是独立的 需要IPC才能与MainProc通信
     * 所以这似乎不会被使用? 但好像又被实际使用了 不知道是怎么通信的
     * 2026/2/21 - Micro (mail@micro.xin)
     */
    public static AppLifecycleCallback EMPTY = new AppLifecycleCallback() {

    };

    public void beforeCreateApplication(String packageName, String processName, Context context) {

    }

    public void beforeApplicationOnCreate(String packageName, String processName, Application application) {

    }

    public void afterApplicationOnCreate(String packageName, String processName, Application application) {

    }
}
