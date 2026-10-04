package xin.micro.blackbox.client.managers;

import android.net.Uri;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.storage.StorageVolume;

import xin.micro.blackbox.server.os.IBStorageManagerService;
import xin.micro.blackbox.share.ServicesNames;

/**
 * Created by Milk on 4/14/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BStorageManager {
    private static BStorageManager sStorageManager = new BStorageManager();
    private IBStorageManagerService mService;

    public static BStorageManager get() {
        return sStorageManager;
    }

    public StorageVolume[] getVolumeList(int uid, String packageName, int flags, int userId) {
        try {
            return getService().getVolumeList(uid, packageName, flags, userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return new StorageVolume[]{};
    }

    public Uri getUriForFile(String file) {
        try {
            return getService().getUriForFile(file);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return null;
    }

    private IBStorageManagerService getService() {
        if (mService != null && mService.asBinder().isBinderAlive()) {
            return mService;
        }
        IBinder binder = ServicesMain.getInstance().getService(ServicesNames.STORAGE_MANAGER);
        if (binder == null) {
            return null;
        }
        mService = IBStorageManagerService.Stub.asInterface(binder);
        return mService;
    }
}
