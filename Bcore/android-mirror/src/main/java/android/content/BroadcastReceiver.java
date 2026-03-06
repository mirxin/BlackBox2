package mirror.android.content;

import android.os.Bundle;
import android.os.IBinder;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefConstructor;
import mirror.RefObject;
import mirror.RefMethod;

public class BroadcastReceiver {
    public static Class<?> TYPE = RefClass.load(BroadcastReceiver.class, "android.content.BroadcastReceiver");
    
    public static class PendingResult {
        public static Class<?> TYPE = RefClass.load(PendingResult.class, "android.content.BroadcastReceiver$PendingResult");
        
        @MethodParams({int.class, String.class, Bundle.class, int.class, boolean.class, boolean.class, IBinder.class, int.class})
        public static RefConstructor<Object> _new;
        
        public static RefObject<Integer> mType;
        public static RefObject<Boolean> mOrderedHint;
        public static RefObject<Boolean> mInitialStickyHint;
        public static RefObject<IBinder> mToken;
        public static RefObject<Integer> mSendingUser;
        public static RefObject<String> mResultData;
        public static RefObject<Bundle> mResultExtras;
        public static RefObject<Boolean> mAbortBroadcast;
        public static RefObject<Boolean> mFinished;
    }

    public static class PendingResultM {
        public static Class<?> TYPE = RefClass.load(PendingResultM.class, "android.content.BroadcastReceiver$PendingResult");
        
        @MethodParams({int.class, String.class, Bundle.class, int.class, boolean.class, boolean.class, IBinder.class, int.class, int.class})
        public static RefConstructor<Object> _new;
        
        public static RefObject<Integer> mType;
        public static RefObject<Boolean> mOrderedHint;
        public static RefObject<Boolean> mInitialStickyHint;
        public static RefObject<IBinder> mToken;
        public static RefObject<Integer> mSendingUser;
        public static RefObject<Integer> mFlags;
        public static RefObject<String> mResultData;
        public static RefObject<Bundle> mResultExtras;
        public static RefObject<Boolean> mAbortBroadcast;
        public static RefObject<Boolean> mFinished;
    }

    public static RefMethod<android.content.BroadcastReceiver.PendingResult> getPendingResult;


    @MethodParams({android.content.BroadcastReceiver.PendingResult.class})
    public static RefMethod<Void> setPendingResult;
}