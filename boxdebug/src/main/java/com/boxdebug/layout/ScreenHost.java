package com.boxdebug.layout;

import org.luckypray.dexkit.result.FieldData;
import org.luckypray.dexkit.result.MethodData;

/** layout 包向 DebugPanel 请求页面跳转 / 弹层的接口。 */
public interface ScreenHost {

    int TAB_SEARCH = 0;
    int TAB_FAVORITES = 1;
    int TAB_LOGS = 2;
    int TAB_SETTINGS = 3;

    void showTab(int tab);

    void openClassSearch(String className);

    void showMethodDetail(MethodData methodData);

    void showFieldDetail(FieldData fieldData);

    void showInfo(String title, String body);
}
