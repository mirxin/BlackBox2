package top.niunaijun.blackboxa.view.setting

import android.os.Bundle
import androidx.preference.Preference
import androidx.preference.PreferenceFragmentCompat
import androidx.preference.SwitchPreferenceCompat
import top.niunaijun.blackboxa.R
import top.niunaijun.blackboxa.util.toast

/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/5/6 22:13
 */
class SettingFragment : PreferenceFragmentCompat() {

    private lateinit var saveLogPref: SwitchPreferenceCompat

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        setPreferencesFromResource(R.xml.setting, rootKey)

        // xp模块跳转

        saveLogPref = findPreference("save_log")!!
        val sharedPreferences =
                requireContext()
                        .getSharedPreferences(
                                requireContext().packageName + "_preferences",
                                android.content.Context.MODE_PRIVATE
                        )
        saveLogPref.isChecked = sharedPreferences.getBoolean("save_log", false)

        saveLogPref.setOnPreferenceChangeListener { _, newValue ->
            val enable = newValue as? Boolean ?: false
            if (enable) {
                requireContext().toast("开启后日志将保存到 /sdcard/blackbox/(name-pid).log，可能需要存储权限")
            } else {
                requireContext().toast("已关闭日志保存")
            }
            true
        }

        // 测试 Hook 按钮
        val testHookPref = findPreference<Preference>("test_hook")
        testHookPref?.setOnPreferenceClickListener {
            testHookFunction()
            true
        }
    }

    private fun testHookFunction() {
        requireContext().toast("一切正常")
    }
}
