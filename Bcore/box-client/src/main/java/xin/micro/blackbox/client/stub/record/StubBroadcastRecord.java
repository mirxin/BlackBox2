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
import android.content.pm.ActivityInfo;

import java.util.ArrayList;

public class StubBroadcastRecord {
    public Intent intent;
    public ArrayList<ActivityInfo> activityInfo;
    public int userId;

    public StubBroadcastRecord(Intent intent, ArrayList<ActivityInfo> activityInfo, int userId) {
        this.intent = intent;
        this.activityInfo = activityInfo;
        this.userId = userId;
    }

    public static void saveStub(Intent shadow, Intent target, ArrayList<ActivityInfo> activityInfo, int userId) {
        shadow.putExtra("_VM_|_target_", target);
        shadow.putParcelableArrayListExtra("_VM_|_activity_info_", activityInfo);
        shadow.putExtra("_VM_|_user_id_", userId);
    }

    public static StubBroadcastRecord create(Intent intent) {
        Intent target = intent.getParcelableExtra("_VM_|_target_");
        ArrayList<ActivityInfo> activityInfo = intent.getParcelableArrayListExtra("_VM_|_activity_info_");
        int userId = intent.getIntExtra("_VM_|_user_id_", 0);
        return new StubBroadcastRecord(target, activityInfo, userId);
    }
}
