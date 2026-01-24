package top.niunaijun.blackboxa.view.setting

import android.content.Intent
import android.os.Bundle
import androidx.preference.Preference
import androidx.preference.PreferenceFragmentCompat
import androidx.preference.SwitchPreference
import androidx.preference.SwitchPreferenceCompat
import top.niunaijun.blackbox.BlackBoxCore
import top.niunaijun.blackbox.utils.compat.BuildCompat
import top.niunaijun.blackboxa.R
import top.niunaijun.blackboxa.util.toast
import xin.micro.jvmhooklib.HookManager
import xin.micro.jvmhooklib.HookCallback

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


        //xp模块跳转

        saveLogPref = findPreference("save_log")!!
        val sharedPreferences = requireContext().getSharedPreferences(requireContext().packageName + "_preferences", android.content.Context.MODE_PRIVATE)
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
        try {
            // 初始化 HookManager
            val hookManager = HookManager.get()
            hookManager.initNative()

            // 创建一个简单的测试类
            class TestClass {
                var value: String = "original"
                fun testMethod(): String {
                    return "test"
                }
            }

            // 创建 Hook 回调
            val callback = object : HookCallback() {
                override fun onBefore(thisObj: Any?, args: Array<Any>?): Array<Any>? {
                    requireContext().toast("Hook before: ${thisObj?.javaClass?.simpleName}")
                    return args
                }

                override fun onAfter(thisObj: Any?, result: Any?): Any? {
                    requireContext().toast("Hook after: $result")
                    return "hooked"
                }
            }

            // Hook 测试方法
            val hookId = hookManager.hookMethod(TestClass::class.java, "testMethod", callback)
            if (hookId != -1) {
                requireContext().toast("Hook 成功，ID: $hookId")
                // 调用被 Hook 的方法
                val obj = TestClass()
                val result = obj.testMethod()
                requireContext().toast("调用结果: $result")
                // 取消 Hook
                hookManager.unhook(hookId)
            } else {
                requireContext().toast("Hook 失败")
            }
        } catch (e: Exception) {
            requireContext().toast("测试出错: ${e.message}")
            e.printStackTrace()
        }
    }
}