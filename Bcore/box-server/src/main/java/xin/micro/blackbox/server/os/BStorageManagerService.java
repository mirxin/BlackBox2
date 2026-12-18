package xin.micro.blackbox.server.os;

import android.net.Uri;
import android.os.Process;
import android.os.RemoteException;
import android.os.storage.StorageVolume;

import java.io.File;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.share.StubManifest;
import xin.micro.blackbox.client.hook.provider.FileProvider;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 4/10/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BStorageManagerService extends IBStorageManagerService.Stub implements ISystemService {
    private static final BStorageManagerService service = new BStorageManagerService();

    public static BStorageManagerService get() {
        return service;
    }

    @Override
    public StorageVolume[] getVolumeList(int uid, String packageName, int flags, int userId) throws RemoteException {
        try {
            StorageVolume[] storageVolumes = mirror.android.os.storage.StorageManager.getVolumeList
                    .call(BUserHandle.getUserId(Process.myUid()), 0);
            // 反射调用失败时可能拿到 null，直接遍历会 NPE 而不是走到下面的兜底。
            if (storageVolumes == null) {
                return new StorageVolume[]{};
            }
            final File emulatedRoot = BEnvironmentX.ExternalRoot.Storage.getEmulatedRoot(userId);
            final boolean isPie = BuildCompat.isPie();
            for (StorageVolume storageVolume : storageVolumes) {
                if (storageVolume == null) {
                    continue;
                }
                mirror.android.os.storage.StorageVolume.mPath.set(storageVolume, emulatedRoot);
                if (isPie) {
                    mirror.android.os.storage.StorageVolume.mInternalPath.set(storageVolume, emulatedRoot);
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
        return FileProvider.getUriForFile(ServiceCore.getInstance().getContext(), StubManifest.getStubFileProvider(), new File(file));
    }

    @Override
    public void systemReady() {

    }
}
