package xin.micro.blackbox.server.os;

import android.content.Context;
import android.net.Uri;
import android.os.Process;
import android.os.RemoteException;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;

import java.io.File;

import xin.micro.blackbox.BEnvironment;
import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.client.hook.provider.FileProvider;

/**
 * Created by Milk on 4/10/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BStorageManagerService extends IBStorageManagerService.Stub implements ISystemService {
    private static BStorageManagerService sService = new BStorageManagerService();
    private StorageManager mStorageManager;

    public static BStorageManagerService get() {
        return sService;
    }

    public BStorageManagerService() {
        mStorageManager = (StorageManager) ProcessCore.getInstance().getContext().getSystemService(Context.STORAGE_SERVICE);
    }

    @Override
    public StorageVolume[] getVolumeList(int uid, String packageName, int flags, int userId) throws RemoteException {
        try {
            StorageVolume[] storageVolumes = mirror.android.os.storage.StorageManager.getVolumeList.call(BUserHandle.getUserId(Process.myUid()), 0);
            for (StorageVolume storageVolume : storageVolumes) {
                mirror.android.os.storage.StorageVolume.mPath.set(storageVolume, BEnvironment.getExternalUserDir(userId));

                if (BuildCompat.isPie()) {
                    mirror.android.os.storage.StorageVolume.mInternalPath.set(storageVolume, BEnvironment.getExternalUserDir(userId));
                }
            }
            return storageVolumes;
        } catch (Exception e) {
            e.printStackTrace();
        }
        return new StorageVolume[]{};
    }

    @Override
    public Uri getUriForFile(String file) throws RemoteException {
        return FileProvider.getUriForFile(ProcessCore.getInstance().getContext(), StubManifest.getStubFileProvider(), new File(file));
    }

    @Override
    public void systemReady() {

    }
}
