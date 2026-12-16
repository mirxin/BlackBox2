package xin.micro.blackbox.server.am;

import android.os.IBinder;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Created by Milk on 4/25/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class UserSpace {
    public final ActiveServices activeServices = new ActiveServices();
    public final ActivityStack stack = new ActivityStack();
    public final Map<IBinder, PendingIntentRecord> intentSenderRecords = new ConcurrentHashMap<>();
}
