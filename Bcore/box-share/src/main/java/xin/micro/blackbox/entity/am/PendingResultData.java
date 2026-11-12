package xin.micro.blackbox.entity.am;

import android.content.BroadcastReceiver;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Parcelable;

import java.util.UUID;

import mirror.android.content.BroadcastReceiver.PendingResult;
import mirror.android.content.BroadcastReceiver.PendingResultM;
import xin.micro.blackbox.utils.compat.BuildCompat;

/** Created by BlackBox on 2022/2/28. */
public class PendingResultData implements Parcelable {
  public int type;
  public boolean orderedHint;
  public boolean initialStickyHint;
  public IBinder token;
  public int sendingUser;
  public int flags;
  public int resultCode;
  public String resultData;
  public Bundle resultExtras;
  public boolean abortBroadcast;
  public boolean finished;
  public String bToken;

  public PendingResultData(BroadcastReceiver.PendingResult pendingResult) {
    bToken = UUID.randomUUID().toString();
    if (BuildCompat.isM()) {
      type = PendingResultM.mType.get(pendingResult);
      orderedHint = PendingResultM.mOrderedHint.get(pendingResult);
      initialStickyHint = PendingResultM.mInitialStickyHint.get(pendingResult);
      token = PendingResultM.mToken.get(pendingResult);
      sendingUser = PendingResultM.mSendingUser.get(pendingResult);
      flags = PendingResultM.mFlags.get(pendingResult);
      resultData = PendingResultM.mResultData.get(pendingResult);
      resultExtras = PendingResultM.mResultExtras.get(pendingResult);
      abortBroadcast = PendingResultM.mAbortBroadcast.get(pendingResult);
      finished = PendingResultM.mFinished.get(pendingResult);
    } else {
      type = PendingResult.mType.get(pendingResult);
      orderedHint = PendingResult.mOrderedHint.get(pendingResult);
      initialStickyHint = PendingResult.mInitialStickyHint.get(pendingResult);
      token = PendingResult.mToken.get(pendingResult);
      sendingUser = PendingResult.mSendingUser.get(pendingResult);
      resultData = PendingResult.mResultData.get(pendingResult);
      resultExtras = PendingResult.mResultExtras.get(pendingResult);
      abortBroadcast = PendingResult.mAbortBroadcast.get(pendingResult);
      finished = PendingResult.mFinished.get(pendingResult);
    }
  }

  public BroadcastReceiver.PendingResult build() {
    if (BuildCompat.isM()) {
      return (BroadcastReceiver.PendingResult) PendingResultM._new.newInstance(
              resultCode,
              resultData,
              resultExtras,
              type,
              orderedHint,
              initialStickyHint,
              token,
              sendingUser,
              flags);
    } else {
      return (BroadcastReceiver.PendingResult) PendingResult._new.newInstance(
              resultCode,
              resultData,
              resultExtras,
              type,
              orderedHint,
              initialStickyHint,
              token,
              sendingUser);
    }
  }

  @Override
  public int describeContents() {
    return 0;
  }

  @Override
  public void writeToParcel(Parcel dest, int flags) {
    dest.writeInt(this.type);
    dest.writeByte(this.orderedHint ? (byte) 1 : (byte) 0);
    dest.writeByte(this.initialStickyHint ? (byte) 1 : (byte) 0);
    dest.writeStrongBinder(this.token);
    dest.writeInt(this.sendingUser);
    dest.writeInt(this.flags);
    dest.writeInt(this.resultCode);
    dest.writeString(this.resultData);
    dest.writeBundle(this.resultExtras);
    dest.writeByte(this.abortBroadcast ? (byte) 1 : (byte) 0);
    dest.writeByte(this.finished ? (byte) 1 : (byte) 0);
    dest.writeString(this.bToken);
  }

  public void readFromParcel(Parcel source) {
    this.type = source.readInt();
    this.orderedHint = source.readByte() != 0;
    this.initialStickyHint = source.readByte() != 0;
    this.token = source.readStrongBinder();
    this.sendingUser = source.readInt();
    this.flags = source.readInt();
    this.resultCode = source.readInt();
    this.resultData = source.readString();
    this.resultExtras = source.readBundle();
    this.abortBroadcast = source.readByte() != 0;
    this.finished = source.readByte() != 0;
    this.bToken = source.readString();
  }

  protected PendingResultData(Parcel in) {
    this.type = in.readInt();
    this.orderedHint = in.readByte() != 0;
    this.initialStickyHint = in.readByte() != 0;
    this.token = in.readStrongBinder();
    this.sendingUser = in.readInt();
    this.flags = in.readInt();
    this.resultCode = in.readInt();
    this.resultData = in.readString();
    this.resultExtras = in.readBundle();
    this.abortBroadcast = in.readByte() != 0;
    this.finished = in.readByte() != 0;
    this.bToken = in.readString();
  }

  public static final Parcelable.Creator<PendingResultData> CREATOR =
      new Parcelable.Creator<PendingResultData>() {
        @Override
        public PendingResultData createFromParcel(Parcel source) {
          return new PendingResultData(source);
        }

        @Override
        public PendingResultData[] newArray(int size) {
          return new PendingResultData[size];
        }
      };

  @Override
  public String toString() {
    return "PendingResultData{"
        + "type="
        + type
        + ", orderedHint="
        + orderedHint
        + ", initialStickyHint="
        + initialStickyHint
        + ", token="
        + token
        + ", sendingUser="
        + sendingUser
        + ", flags="
        + flags
        + ", resultCode="
        + resultCode
        + ", resultData='"
        + resultData
        + '\''
        + ", resultExtras="
        + resultExtras
        + ", abortBroadcast="
        + abortBroadcast
        + ", finished="
        + finished
        + '}';
  }
}