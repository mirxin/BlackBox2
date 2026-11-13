package xin.micro.blackboxa.view.plugins;

import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;

import xin.micro.blackbox.share.plugins.PluginDescriptor;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackboxa.R;
import xin.micro.blackboxa.databinding.ItemPluginBinding;
import xin.micro.blackboxa.view.base.BaseAdapter;

/**
 * 插件列表适配器。
 *
 * <p>每行右侧是一个 {@link androidx.appcompat.widget.SwitchCompat} 滑动开关，
 * 控制插件是否启用。开关只是 UI：真正的文件名切换（{@code <id>.zip}
 * &lt;-&gt; {@code <id>.zip.disable}）由 {@link PluginManagerActivity} 交给
 * {@code PluginManager.setPluginEnabled} 完成。</p>
 */
public class PluginAdapter extends BaseAdapter<ItemPluginBinding, PluginDescriptor> {

    /** 开关回调；只在用户手动滑动时触发，程序化 setChecked 不会回调。 */
    public interface OnToggleListener {
        void onToggle(int position, PluginDescriptor plugin, boolean enabled);
    }

    /** 「进入」按钮回调：打开插件自己注册的界面。 */
    public interface OnOpenUiListener {
        void onOpenUi(PluginDescriptor plugin);
    }

    private OnToggleListener onToggleListener;
    private OnOpenUiListener onOpenUiListener;

    public void setOnToggleListener(OnToggleListener listener) {
        this.onToggleListener = listener;
    }

    public void setOnOpenUiListener(OnOpenUiListener listener) {
        this.onOpenUiListener = listener;
    }

    @Override
    public ItemPluginBinding getViewBinding(ViewGroup parent) {
        return ItemPluginBinding.inflate(LayoutInflater.from(parent.getContext()), parent, false);
    }

    @Override
    public void initView(ItemPluginBinding binding, int position, PluginDescriptor data) {
        binding.name.setText(data.name);
        binding.description.setText(data.description + "  " + data.id + " v" + data.versionCode);

        if (data.enabled) {
            binding.state.setText(R.string.plugin_state_enabled);
            binding.state.setTextColor(binding.getRoot().getContext().getColor(R.color.plugin_enabled));
        } else {
            binding.state.setText(binding.getRoot().getContext()
                    .getString(R.string.plugin_state_disabled, data.id));
            binding.state.setTextColor(binding.getRoot().getContext().getColor(R.color.plugin_disabled));
        }

        // 进程入口摘要：client(BAppClient) / main(宿主主进程) / service(:black) 的哪些被声明。
        // 插件不会在每个进程都加载，这个信息比「已启用」更能解释「为什么这个插件在我这儿没反应」。
        binding.entries.setText(binding.getRoot().getContext()
                .getString(R.string.plugin_entries, data.describeEntries()));

        // 「进入」入口只对注册过界面的插件显示：没注册的话点进去只能是空白页
        boolean hasUi = PluginManager.getUiPage(data.id) != null;
        binding.openUi.setVisibility(hasUi ? View.VISIBLE : View.GONE);
        binding.openUi.setOnClickListener(v -> {
            if (onOpenUiListener != null) {
                onOpenUiListener.onOpenUi(data);
            }
        });

        // 复用行时必须先解绑，否则 setChecked() 会触发上一次绑定的监听，
        // 在滚动时把别的插件误启用 / 禁用。
        binding.switchEnable.setOnCheckedChangeListener(null);
        binding.switchEnable.setChecked(data.enabled);
        binding.switchEnable.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (isChecked != data.enabled && onToggleListener != null) {
                onToggleListener.onToggle(position, data, isChecked);
            }
        });
    }
}
