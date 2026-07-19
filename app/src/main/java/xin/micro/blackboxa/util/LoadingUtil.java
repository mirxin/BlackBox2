package xin.micro.blackboxa.util;

import android.app.ProgressDialog;
import android.content.Context;

public final class LoadingUtil {
    private LoadingUtil() {
    }

    public static ProgressDialog createLoadingDialog(Context context) {
        ProgressDialog dialog = new ProgressDialog(context);
        dialog.setMessage("请稍候");
        dialog.setIndeterminate(true);
        dialog.setCancelable(false);
        dialog.setCanceledOnTouchOutside(false);
        return dialog;
    }

    public static void showLoading(ProgressDialog dialog) {
        if (dialog != null && !dialog.isShowing()) {
            dialog.show();
        }
    }

    public static void hideLoading(ProgressDialog dialog) {
        if (dialog != null && dialog.isShowing()) {
            dialog.dismiss();
        }
    }
}
