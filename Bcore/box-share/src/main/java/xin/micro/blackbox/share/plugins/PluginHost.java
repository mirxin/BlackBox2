/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.share.plugins;

import android.net.Uri;

/**
 * 宿主提供给插件界面的能力。
 *
 * <p>插件没有自己的 Activity / 资源，凡是要「宿主 Activity 才能做的事」都从这里走。
 * 目前只有两件：选一个文件、弹一条 Toast。接口刻意用回调而不是
 * {@code startActivityForResult}：宿主侧用的是 androidx 的
 * {@code ActivityResultLauncher}，与已废弃的回调链路不兼容。</p>
 */
public interface PluginHost {

    /** 选文件的结果回调。 */
    interface FilePickCallback {
        /**
         * @param uri 选中的文件；用户取消时为 {@code null}
         */
        void onPicked(Uri uri);
    }

    /**
     * 打开系统文件选择器。
     *
     * @param mimeType MIME 过滤，例如 {@code "* /*"}
     * @param callback 结果回调，主线程
     */
    void pickFile(String mimeType, FilePickCallback callback);

    /** 弹一条短 Toast。 */
    void toast(CharSequence text);
}
