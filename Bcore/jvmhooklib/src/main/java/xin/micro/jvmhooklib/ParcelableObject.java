// xin/micro/jvmhooklib/ParcelableObject.java
package xin.micro.jvmhooklib;

import android.os.Parcel;
import android.os.Parcelable;

public class ParcelableObject implements Parcelable {
    private Object mObject;

    public ParcelableObject() {
    }

    public ParcelableObject(Object obj) {
        mObject = obj;
    }

    public Object getObject() {
        return mObject;
    }

    public void setObject(Object obj) {
        mObject = obj;
    }

    protected ParcelableObject(Parcel in) {
        mObject = in.readValue(getClass().getClassLoader());
    }

    public static final Creator<ParcelableObject> CREATOR = new Creator<ParcelableObject>() {
        @Override
        public ParcelableObject createFromParcel(Parcel in) {
            return new ParcelableObject(in);
        }

        @Override
        public ParcelableObject[] newArray(int size) {
            return new ParcelableObject[size];
        }
    };

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeValue(mObject);
    }
}