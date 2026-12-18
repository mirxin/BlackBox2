package xin.micro.blackbox.client.managers;

import android.os.IBinder;
import android.os.RemoteException;

import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.server.user.IBUserManagerService;
import xin.micro.blackbox.share.ServicesNames;

/**
 * Created by Milk on 4/28/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BUserManager {
    private static final BUserManager userManager = new BUserManager();
    private IBUserManagerService service;

    public static BUserManager get() {
        return userManager;
    }

    public BUserInfo createUser(int userId) {
        try {
            return getService().createUser(userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    public void deleteUser(int userId) {
        try {
            getService().deleteUser(userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
    }

    public List<BUserInfo> getUsers() {
        try {
            return getService().getUsers();
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    private IBUserManagerService getService() {
        if (service != null && service.asBinder().isBinderAlive()) {
            return service;
        }
        IBinder binder = ServicesMain.getInstance().getService(ServicesNames.USER_MANAGER);
        if (binder == null) {
            return null;
        }
        service = IBUserManagerService.Stub.asInterface(binder);
        return service;
    }
}
