package xin.micro.blackboxa.view.setting;

import android.content.Context;
import android.os.Bundle;

import androidx.annotation.Nullable;
import androidx.preference.Preference;
import androidx.preference.PreferenceFragmentCompat;
import androidx.preference.SwitchPreferenceCompat;

import xin.micro.blackboxa.R;
import xin.micro.blackboxa.util.ToastEx;
import xin.micro.blackboxa.util.VirtualAppLogger;

public class SettingFragment extends PreferenceFragmentCompat {
    private SwitchPreferenceCompat saveLogPref;

    @Override
    public void onCreatePreferences(@Nullable Bundle savedInstanceState, @Nullable String rootKey) {
        setPreferencesFromResource(R.xml.setting, rootKey);

        saveLogPref = findPreference("save_log");
        if (saveLogPref == null) {
            return;
        }

        Context context = requireContext();
        saveLogPref.setChecked(context.getSharedPreferences(context.getPackageName() + "_preferences", Context.MODE_PRIVATE)
                .getBoolean("save_log", false));

        saveLogPref.setOnPreferenceChangeListener((preference, newValue) -> {
            boolean enable = newValue instanceof Boolean && (Boolean) newValue;
            Context prefsContext = requireContext();
            prefsContext.getSharedPreferences(prefsContext.getPackageName() + "_preferences", Context.MODE_PRIVATE)
                    .edit()
                    .putBoolean("save_log", enable)
                    .apply();

            if (enable) {
                ToastEx.toast(requireContext(), "开启后日志将保存到 /sdcard/blackbox/(name-pid).log，可能需要存储权限");
            } else {
                VirtualAppLogger.stopAllLogging();
                ToastEx.toast(requireContext(), "已关闭日志保存");
            }
            return true;
        });

        Preference testHookPref = findPreference("test_hook");
        if (testHookPref != null) {
            testHookPref.setOnPreferenceClickListener(preference -> {
                testHookFunction();
                return true;
            });
        }
    }

    private void testHookFunction() {
        ToastEx.toast(requireContext(), "一切正常");
    }
}
