package xin.micro.blackboxa.view.setting

import android.os.Bundle
import xin.micro.blackboxa.R
import xin.micro.blackboxa.databinding.ActivitySettingBinding
import xin.micro.blackboxa.util.inflate
import xin.micro.blackboxa.view.base.BaseActivity

class SettingActivity : BaseActivity() {

    private val viewBinding: ActivitySettingBinding by inflate()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(viewBinding.root)
        initToolbar(viewBinding.toolbarLayout.toolbar, R.string.setting, true)
        supportFragmentManager.beginTransaction()
                .replace(R.id.fragment, SettingFragment())
                .commit()
    }

}