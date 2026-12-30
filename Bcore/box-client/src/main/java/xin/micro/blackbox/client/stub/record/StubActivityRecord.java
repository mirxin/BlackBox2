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

public class StubActivityRecord {
    public static final String KEY_ACTIVITY_RECORD_ID = "_VM_|_activity_record_id_v_";

    public int userId;
    public ActivityInfo activityInfo;
    public Intent target;
    // String, not a Binder: the server-side ActivityRecord is only a proxy in this process.
    public String activityRecordId;

    public StubActivityRecord(int userId, ActivityInfo activityInfo, Intent target, String activityRecordId) {
        this.userId = userId;
        this.activityInfo = activityInfo;
        this.target = target;
        this.activityRecordId = activityRecordId;
    }

    public static void saveStub(Intent shadow, Intent target, ActivityInfo activityInfo, String activityRecordId, int userId) {
        shadow.putExtra("_VM_|_user_id_", userId);
        shadow.putExtra("_VM_|_activity_info_", activityInfo);
        shadow.putExtra("_VM_|_target_", target);
        shadow.putExtra(KEY_ACTIVITY_RECORD_ID, activityRecordId);
    }

    public static StubActivityRecord create(Intent intent) {
        int userId = intent.getIntExtra("_VM_|_user_id_", 0);
        ActivityInfo activityInfo = intent.getParcelableExtra("_VM_|_activity_info_");
        Intent target = intent.getParcelableExtra("_VM_|_target_");
        String activityRecordId = intent.getStringExtra(KEY_ACTIVITY_RECORD_ID);
        return new StubActivityRecord(userId, activityInfo, target, activityRecordId);
    }
}
