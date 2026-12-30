/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
