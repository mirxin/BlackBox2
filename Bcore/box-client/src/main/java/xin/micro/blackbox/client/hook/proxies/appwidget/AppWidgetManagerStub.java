package xin.micro.blackbox.client.hook.proxies.appwidget;

import android.content.Context;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.appwidget.IAppWidgetService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Created by Milk on 4/5/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class AppWidgetManagerStub extends BinderInvocationStub {

    public AppWidgetManagerStub() {
        super(ServiceManager.getService.call(Context.APPWIDGET_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IAppWidgetService.Stub.asInterface.call(ServiceManager.getService.call(Context.APPWIDGET_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.APPWIDGET_SERVICE);
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceAllAppPkg(args);
        return super.invoke(proxy, method, args);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("startListening", new int[0]));
        addMethodHook(new ResultStaticMethodHook("stopListening", 0));
        addMethodHook(new ResultStaticMethodHook("allocateAppWidgetId", 0));
        addMethodHook(new ResultStaticMethodHook("deleteAppWidgetId", 0));
        addMethodHook(new ResultStaticMethodHook("deleteHost", 0));
        addMethodHook(new ResultStaticMethodHook("deleteAllHosts", 0));
        addMethodHook(new ResultStaticMethodHook("getAppWidgetViews", null));
        addMethodHook(new ResultStaticMethodHook("getAppWidgetIdsForHost", null));
        addMethodHook(new ResultStaticMethodHook("createAppWidgetConfigIntentSender", null));
        addMethodHook(new ResultStaticMethodHook("updateAppWidgetIds", 0));
        addMethodHook(new ResultStaticMethodHook("updateAppWidgetOptions", 0));
        addMethodHook(new ResultStaticMethodHook("getAppWidgetOptions", null));
        addMethodHook(new ResultStaticMethodHook("partiallyUpdateAppWidgetIds", 0));
        addMethodHook(new ResultStaticMethodHook("updateAppWidgetProvider", 0));
        addMethodHook(new ResultStaticMethodHook("notifyAppWidgetViewDataChanged", 0));
        addMethodHook(new ResultStaticMethodHook("getInstalledProvidersForProfile", null));
        addMethodHook(new ResultStaticMethodHook("getAppWidgetInfo", null));
        addMethodHook(new ResultStaticMethodHook("hasBindAppWidgetPermission", false));
        addMethodHook(new ResultStaticMethodHook("setBindAppWidgetPermission", 0));
        addMethodHook(new ResultStaticMethodHook("bindAppWidgetId", false));
        addMethodHook(new ResultStaticMethodHook("bindRemoteViewsService", 0));
        addMethodHook(new ResultStaticMethodHook("unbindRemoteViewsService", 0));
        addMethodHook(new ResultStaticMethodHook("getAppWidgetIds", new int[0]));
        addMethodHook(new ResultStaticMethodHook("isBoundWidgetPackage", false));
    }
}
