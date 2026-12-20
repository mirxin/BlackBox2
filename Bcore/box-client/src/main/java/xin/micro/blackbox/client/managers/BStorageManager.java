package xin.micro.blackbox.client.managers;

import android.net.Uri;
import android.os.storage.StorageVolume;

import xin.micro.blackbox.server.os.IBStorageManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BStorageManager extends BlackManager<IBStorageManagerService> {
    private static final BStorageManager storageManager = new BStorageManager();

    public static BStorageManager get() {
        return storageManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.STORAGE_MANAGER;
    }

    public StorageVolume[] getVolumeList(int uid, String packageName, int flags, int userId) {
        StorageVolume[] volumes = call(s -> s.getVolumeList(uid, packageName, flags, userId), null);
        return volumes != null ? volumes : new StorageVolume[]{};
    }

    public Uri getUriForFile(String file) {
        return call(s -> s.getUriForFile(file), null);
    }
}
