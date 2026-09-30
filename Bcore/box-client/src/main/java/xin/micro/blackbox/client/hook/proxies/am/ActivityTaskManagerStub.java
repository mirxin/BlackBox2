package xin.micro.blackbox.client.hook.proxies.am;

import android.content.Intent;
import android.content.pm.ResolveInfo;
import android.os.Bundle;
import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.app.IActivityTaskManager;
import mirror.android.os.ServiceManager;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.StartActivityCompat;

import static android.content.pm.PackageManager.GET_META_DATA;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ActivityTaskManagerStub extends BinderInvocationStub {
    public static final String TAG = "ActivityTaskManager";

    public ActivityTaskManagerStub() {
        super(ServiceManager.getService.call("activity_task"));
    }

    @Override
    protected Object getWho() {
        return IActivityTaskManager.Stub.asInterface.call(ServiceManager.getService.call("activity_task"));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService("activity_task");
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new CommonStub.StartActivity());
        addMethodHook(new CommonStub.StartActivities());
        addMethodHook(new CommonStub.ActivityDestroyed());
        addMethodHook(new CommonStub.ActivityResumed());
        addMethodHook(new CommonStub.FinishActivity());
        addMethodHook(new CommonStub.GetCallingPackage());
        addMethodHook(new CommonStub.GetCallingActivity());
        addMethodHook(new CommonStub.GetTasks());
        addMethodHook(new CommonStub.SetTaskDescription());
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

}
