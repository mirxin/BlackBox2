package xin.micro.blackbox.server;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.text.TextUtils;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.utils.compat.BundleCompat;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class BindProvider extends ContentProvider {

    private static final String METHOD_VM = "VM";
    private static final String KEY_SERVER_NAME = "_VM_|_server_name_";
    private static final String KEY_SERVER = "_VM_|_server_";

    @Override
    public boolean onCreate() {
        return initSystem();
    }

    private boolean initSystem() {
        BlackBoxSystem.getSystem().startup();
        return true;
    }

    @Nullable
    @Override
    public Bundle call(@NonNull String method, @Nullable String arg, @Nullable Bundle extras) {
        if (!METHOD_VM.equals(method)) {
            return super.call(method, arg, extras);
        }
        // 没带 extras（或没指定服务名）时退回默认的 V_SERVICE，两条分支合并成一次取值。
        String name = extras == null ? null : extras.getString(KEY_SERVER_NAME);
        if (TextUtils.isEmpty(name)) {
            name = ServicesNames.V_SERVICE;
        }
        Bundle bundle = new Bundle();
        BundleCompat.putBinder(bundle, KEY_SERVER, ServiceManager.getService(name));
        return bundle;
    }

    @Nullable
    @Override
    public Cursor query(@NonNull Uri uri, @Nullable String[] projection, @Nullable String selection, @Nullable String[] selectionArgs, @Nullable String sortOrder) {
        return null;
    }

    @Nullable
    @Override
    public String getType(@NonNull Uri uri) {
        return null;
    }

    @Nullable
    @Override
    public Uri insert(@NonNull Uri uri, @Nullable ContentValues values) {
        return null;
    }

    @Override
    public int delete(@NonNull Uri uri, @Nullable String selection, @Nullable String[] selectionArgs) {
        return 0;
    }

    @Override
    public int update(@NonNull Uri uri, @Nullable ContentValues values, @Nullable String selection, @Nullable String[] selectionArgs) {
        return 0;
    }
}
