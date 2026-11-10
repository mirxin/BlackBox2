package xin.micro.blackboxa.view.xposed;

import android.view.LayoutInflater;
import android.view.ViewGroup;

import androidx.core.content.ContextCompat;

import xin.micro.blackbox.xposed.manage.XposedModuleEntry;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.databinding.ItemXposedModuleBinding;
import xin.micro.blackboxa.view.base.BaseAdapter;

/**
 * Xposed 模块列表适配器。
 *
 * <p>每行右侧是启用开关，只负责回调；真正把状态写进 {@code config.json} 的是
 * {@link XposedManagerActivity} → {@code XposedModuleManager.setModuleEnabled}。</p>
 *
 * <p>行手势与插件管理页保持一致：<b>长按删除</b>、<b>点击看作用域/诊断</b>。坏条目
 * （APK 缺失 / 不是合法模块）的开关被禁用，但长按删除仍然可用 —— 否则用户没法清掉它。</p>
 *
 * <p>中间那行显示<b>模块 API 版本与诊断摘要</b>：这是用户反馈「模块加载不了」时的
 * 第一手信息。声明版本高于框架实现的 82 时会标黄提示。</p>
 */
public class XposedModuleAdapter extends BaseAdapter<ItemXposedModuleBinding, XposedModuleEntry> {

    /** 框架实现的 Xposed API 版本，与 {@code XposedBridge.XPOSED_BRIDGE_VERSION} 一致。 */
    private static final int FRAMEWORK_API_VERSION = 82;

    /** 开关回调；只在用户手动滑动时触发。 */
    public interface OnToggleListener {
        void onToggle(int position, XposedModuleEntry module, boolean enabled);
    }

    private OnToggleListener onToggleListener;

    public void setOnToggleListener(OnToggleListener listener) {
        this.onToggleListener = listener;
    }

    @Override
    public ItemXposedModuleBinding getViewBinding(ViewGroup parent) {
        return ItemXposedModuleBinding.inflate(LayoutInflater.from(parent.getContext()), parent, false);
    }

    @Override
    public void initView(ItemXposedModuleBinding binding, int position, XposedModuleEntry data) {
        binding.name.setText(data.getId());

        String scope = binding.getRoot().getContext()
                .getString(R.string.xposed_scope, data.getScopeText());
        binding.detail.setText(data.getApkName() + "  " + scope);

        // API 版本 + 诊断摘要。api 版本读不到时显示「API 未声明」。
        binding.api.setText(buildApiLine(binding.getRoot().getContext(), data));

        switch (data.getState()) {
            case APK_MISSING:
                binding.state.setText(R.string.xposed_state_apk_missing);
                binding.state.setTextColor(ContextCompat.getColor(
                        binding.getRoot().getContext(), R.color.plugin_disabled));
                break;
            case INVALID:
                binding.state.setText(binding.getRoot().getContext()
                        .getString(R.string.xposed_state_invalid) + "：" + data.getDetail());
                binding.state.setTextColor(ContextCompat.getColor(
                        binding.getRoot().getContext(), R.color.plugin_disabled));
                break;
            case OK:
            default:
                binding.state.setText(data.isEnabled()
                        ? R.string.xposed_state_enabled : R.string.xposed_state_disabled);
                binding.state.setTextColor(ContextCompat.getColor(binding.getRoot().getContext(),
                        data.isEnabled() ? R.color.plugin_enabled : R.color.plugin_disabled));
                break;
        }

        // 复用行时必须先解绑，否则 setChecked() 会触发上一次绑定的监听，
        // 滚动时把别的模块误启用 / 停用（插件列表里踩过同样的坑）。
        binding.switchEnable.setOnCheckedChangeListener(null);
        binding.switchEnable.setChecked(data.isEnabled());
        // 坏掉的条目不给切换：改了也不会生效，只会让人困惑
        binding.switchEnable.setEnabled(!data.isBroken());
        binding.switchEnable.setAlpha(data.isBroken() ? 0.4f : 1f);
        binding.switchEnable.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (isChecked != data.isEnabled() && onToggleListener != null) {
                onToggleListener.onToggle(position, data, isChecked);
            }
        });
    }

    /**
     * 拼「API 82 · 1 个入口 / 无 native / classes.dex 正常」这一行。
     *
     * <p>API 版本高于 82 时用醒目颜色（plugin_enabled 的绿色反而是「正常」的语义，
     * 这里刻意用同样的高对比色而不是红色 —— 版本高不等于一定失败，只是需要留意）。</p>
     */
    private CharSequence buildApiLine(android.content.Context context, XposedModuleEntry data) {
        String apiText = data.getApiVersionText();
        String apiPart;
        if (apiText == null || apiText.isEmpty()) {
            apiPart = context.getString(R.string.xposed_api_undeclared);
        } else {
            int declared = parseApiVersion(apiText);
            if (declared > FRAMEWORK_API_VERSION) {
                apiPart = context.getString(R.string.xposed_api_too_new, apiText);
                return apiPart + "  ·  " + safeDiagnostic(data);
            }
            apiPart = context.getString(R.string.xposed_api_ok, apiText);
        }
        return apiPart + "  ·  " + safeDiagnostic(data);
    }

    private static String safeDiagnostic(XposedModuleEntry data) {
        String diagnostic = data.getDiagnostic();
        return diagnostic == null || diagnostic.isEmpty() ? "-" : diagnostic;
    }

    /** 从 {@code "API 82"} 里取出 82；解析不出来返回 -1。 */
    private static int parseApiVersion(String apiText) {
        try {
            String digits = apiText.replaceAll("[^0-9]", "");
            return digits.isEmpty() ? -1 : Integer.parseInt(digits);
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
