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
package xin.micro.blackbox.client.stub.record;

import android.content.Intent;
import android.content.pm.ServiceInfo;

public class StubServiceRecord {
    public Intent serviceIntent;
    public ServiceInfo serviceInfo;
    public int userId;
    public int startId;

    public StubServiceRecord(Intent serviceIntent, ServiceInfo serviceInfo, int userId, int startId) {
        this.serviceIntent = serviceIntent;
        this.serviceInfo = serviceInfo;
        this.userId = userId;
        this.startId = startId;
    }

    public static void saveStub(Intent shadow, Intent target, ServiceInfo serviceInfo, int userId, int startId) {
        shadow.putExtra("_VM_|_target_", target);
        shadow.putExtra("_VM_|_service_info_", serviceInfo);
        shadow.putExtra("_VM_|_user_id_", userId);
        shadow.putExtra("_VM_|_start_id_", startId);
    }

    public static StubServiceRecord create(Intent intent) {
        Intent target = intent.getParcelableExtra("_VM_|_target_");
        ServiceInfo serviceInfo = intent.getParcelableExtra("_VM_|_service_info_");
        int userId = intent.getIntExtra("_VM_|_user_id_", 0);
        int startId = intent.getIntExtra("_VM_|_start_id_", 0);
        return new StubServiceRecord(target, serviceInfo, userId, startId);
    }
}
