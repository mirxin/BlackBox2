package xin.micro.blackbox.client.hook.provider;

import android.content.Context;
import android.content.pm.ProviderInfo;
import android.net.Uri;

import java.io.File;
import java.util.List;


import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.client.frameworks.BStorageManager;

/**
 * Created by Milk on 4/18/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class FileProviderHandler {

    public static Uri convertFileUri(Context context, Uri uri) {
        if (BuildCompat.isN()) {
            List<ProviderInfo> providers = BClient.getProviders();
            for (ProviderInfo provider : providers) {
                try {
                    File fileForUri = FileProvider.getFileForUri(context, provider.authority, uri);
                    if (fileForUri != null && fileForUri.exists()) {
                        return BStorageManager.get().getUriForFile(fileForUri.getAbsolutePath());
                    }
                } catch (Exception ignored) {
                }
            }
        }
        return uri;
    }
}
