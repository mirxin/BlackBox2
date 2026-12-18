package xin.micro.blackbox.server.am;

import android.content.Intent;

import java.util.LinkedList;
import java.util.List;

/**
 * Created by Milk on 4/9/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>调用方（{@link ActivityStack}）在遍历过程中标记 finished 时用
 * {@code synchronized (task.activities)} 加锁，而这里原先的方法级 {@code synchronized}
 * 锁的是 {@code this}：同一份数据两把互不排斥的锁。现在统一改为锁 {@link #activities}，
 * 与调用方的写法一致。</p>
 */
public class TaskRecord {
    public final List<ActivityRecord> activities = new LinkedList<>();
    public int id;
    public int userId;
    public String taskAffinity;
    public Intent rootIntent;

    public TaskRecord(int id, int userId, String taskAffinity) {
        this.id = id;
        this.userId = userId;
        this.taskAffinity = taskAffinity;
    }

    public boolean needNewTask() {
        synchronized (activities) {
            for (ActivityRecord activity : activities) {
                if (!activity.finished) {
                    return false;
                }
            }
            return true;
        }
    }

    public void addTopActivity(ActivityRecord record) {
        if (record == null) {
            return;
        }
        synchronized (activities) {
            activities.add(record);
        }
    }

    public void removeActivity(ActivityRecord record) {
        if (record == null) {
            return;
        }
        synchronized (activities) {
            activities.remove(record);
        }
    }

    public ActivityRecord getTopActivityRecord() {
        synchronized (activities) {
            for (int i = activities.size() - 1; i >= 0; i--) {
                ActivityRecord activityRecord = activities.get(i);
                if (!activityRecord.finished) {
                    return activityRecord;
                }
            }
            return null;
        }
    }
}
