package xin.micro.blackboxa.util;

import android.content.Context;
import android.widget.Toast;

public final class ToastEx {
    private ToastEx() {
    }

    public static void toast(Context context, String msg) {
        Toast.makeText(context, msg, Toast.LENGTH_LONG).show();
    }
}
