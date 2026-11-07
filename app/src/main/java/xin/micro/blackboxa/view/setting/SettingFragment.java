package xin.micro.blackboxa.view.setting;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;
import androidx.preference.Preference;
import androidx.preference.PreferenceFragmentCompat;
import androidx.preference.SwitchPreferenceCompat;

import xin.micro.blackboxa.R;
import xin.micro.blackboxa.util.PerfMonitor;
import xin.micro.blackboxa.util.ToastEx;

public class SettingFragment extends PreferenceFragmentCompat {
    private SwitchPreferenceCompat saveLogPref;
    private SwitchPreferenceCompat perfMonitorPref;

    /** 用户点了「去授权悬浮窗」，回来时若权限已授予就自动打开开关。 */
    private boolean pendingPerfMonitorEnable;

    private final ActivityResultLauncher<Intent> overlayPermissionLauncher =
            registerForActivityResult(new ActivityResultContracts.StartActivityForResult(), result -> {
                if (!pendingPerfMonitorEnable) {
                    return;
                }
                pendingPerfMonitorEnable = false;
                if (PerfMonitor.canDrawOverlays(requireContext())) {
                    applyPerfMonitor(true);
                } else {
                    ToastEx.toast(requireContext(), getString(R.string.perf_monitor_no_overlay));
                    syncPerfMonitorPreference(false);
                }
            });

    @Override
    public void onCreatePreferences(@Nullable Bundle savedInstanceState, @Nullable String rootKey) {
        setPreferencesFromResource(R.xml.setting, rootKey);

        saveLogPref = findPreference("save_log");
        if (saveLogPref != null) {
            initSaveLogPreference(saveLogPref);
        }

        initPerfMonitorPreference();

        Preference testHookPref = findPreference("test_hook");
        if (testHookPref != null) {
            testHookPref.setOnPreferenceClickListener(preference -> {
                testHookFunction();
                return true;
            });
        }
    }

    private void initSaveLogPreference(SwitchPreferenceCompat pref) {
        Context context = requireContext();
        pref.setChecked(context.getSharedPreferences(context.getPackageName() + "_preferences", Context.MODE_PRIVATE)
                .getBoolean("save_log", false));

        pref.setOnPreferenceChangeListener((preference, newValue) -> {
            boolean enable = newValue instanceof Boolean && (Boolean) newValue;
            Context prefsContext = requireContext();
            prefsContext.getSharedPreferences(prefsContext.getPackageName() + "_preferences", Context.MODE_PRIVATE)
                    .edit()
                    .putBoolean("save_log", enable)
                    .apply();

            if (enable) {
                ToastEx.toast(requireContext(), "开启后日志将保存到 /sdcard/blackbox/(name-pid).log，可能需要存储权限");
            } else {
                ToastEx.toast(requireContext(), "已关闭日志保存");
            }
            return true;
        });
    }

    private void initPerfMonitorPreference() {
        perfMonitorPref = findPreference(PerfMonitor.PREF_KEY);
        if (perfMonitorPref == null) {
            return;
        }
        // 以「悬浮窗是否真的在显示」为准，避免进程重启后开关与实际状态不一致
        perfMonitorPref.setChecked(PerfMonitor.isRunning());
        perfMonitorPref.setOnPreferenceChangeListener((preference, newValue) -> {
            boolean enable = newValue instanceof Boolean && (Boolean) newValue;
            if (enable) {
                // 启用前先检查悬浮窗权限；没有就引导去系统设置，等回来再决定
                if (!PerfMonitor.canDrawOverlays(requireContext())) {
                    pendingPerfMonitorEnable = true;
                    requestOverlayPermission();
                    syncPerfMonitorPreference(false);
                    return false;
                }
                return applyPerfMonitor(true);
            }
            return applyPerfMonitor(false);
        });
    }

    /**
     * 打开 / 关闭监测，并持久化开关状态。
     *
     * @return 是否允许开关切到目标状态（false 时 SwitchPreference 会回滚）
     */
    private boolean applyPerfMonitor(boolean enable) {
        Context context = requireContext();
        if (enable) {
            boolean started = PerfMonitor.start(context);
            if (!started) {
                ToastEx.toast(context, getString(R.string.perf_monitor_no_overlay));
                syncPerfMonitorPreference(false);
                return false;
            }
        } else {
            PerfMonitor.stop();
        }
        context.getSharedPreferences(context.getPackageName() + "_preferences", Context.MODE_PRIVATE)
                .edit()
                .putBoolean(PerfMonitor.PREF_KEY, enable)
                .apply();
        syncPerfMonitorPreference(enable);
        return true;
    }

    private void syncPerfMonitorPreference(boolean checked) {
        if (perfMonitorPref != null && perfMonitorPref.isChecked() != checked) {
            perfMonitorPref.setChecked(checked);
        }
    }

    private void requestOverlayPermission() {
        Context context = requireContext();
        Intent intent = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                Uri.parse("package:" + context.getPackageName()));
        try {
            overlayPermissionLauncher.launch(intent);
        } catch (ActivityNotFoundException error) {
            // 少数 ROM 没有这个页面，退回应用详情页
            try {
                overlayPermissionLauncher.launch(new Intent(
                        Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        Uri.parse("package:" + context.getPackageName())));
            } catch (Exception ignored) {
                pendingPerfMonitorEnable = false;
                ToastEx.toast(context, getString(R.string.perf_monitor_no_overlay));
            }
        }
    }

    private void testHookFunction() {
        ToastEx.toast(requireContext(), "一切正常");
    }
}
