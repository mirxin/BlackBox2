// IBStorageManagerService.aidl
package xin.micro.blackbox.server.os;

import android.os.storage.StorageVolume;
import android.net.Uri;

import java.lang.String;

// Declare any non-default types here with import statements

interface IBStorageManagerService {
      StorageVolume[] getVolumeList(int uid, String packageName, int flags, int userId);
      Uri getUriForFile(String file);
}
