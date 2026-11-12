package xin.micro.blackbox.client.stub.record;

import android.content.Intent;
import android.content.pm.ActivityInfo;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class StubActivityRecord {
    public static final String KEY_ACTIVITY_RECORD_ID = "_VM_|_activity_record_id_v_";

    public int userId;
    public ActivityInfo activityInfo;
    public Intent target;
    /**
     * Identifier of the server side {@code ActivityRecord}. It is a plain String on purpose: the
     * record Binder is created in the server process, so it is only ever a BinderProxy in the
     * client process and can not be cast back to an ActivityRecord when the client reports the
     * activity as created.
     */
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
