package xin.micro.blackboxa.view.link;

import android.view.LayoutInflater;
import android.view.ViewGroup;

import xin.micro.blackboxa.data.LinkProcess;
import xin.micro.blackboxa.databinding.ItemLinkProcessBinding;
import xin.micro.blackboxa.view.base.BaseAdapter;

/**
 * 已注册进程列表适配器。
 *
 * <p>点击行 = 查看详情（暂未实现额外操作），点击右侧按钮 = 发远程自杀请求。按钮回调
 * 由 {@link LinkProcessActivity} 处理，它负责真正的跨进程调用与结果提示。</p>
 */
public class LinkProcessAdapter extends BaseAdapter<ItemLinkProcessBinding, LinkProcess> {

    /** 自杀按钮回调。 */
    public interface OnQuitListener {
        void onQuit(LinkProcess process);
    }

    private OnQuitListener onQuitListener;

    public void setOnQuitListener(OnQuitListener listener) {
        this.onQuitListener = listener;
    }

    @Override
    public ItemLinkProcessBinding getViewBinding(ViewGroup parent) {
        return ItemLinkProcessBinding.inflate(LayoutInflater.from(parent.getContext()), parent, false);
    }

    @Override
    public void initView(ItemLinkProcessBinding binding, int position, LinkProcess data) {
        binding.name.setText(data.displayName());
        binding.detail.setText(data.detail());
        // 每行必须重新绑定监听：BaseAdapter 复用 ViewHolder，不换监听会把上一次的
        // 闭包（旧页面里的 data）留在按钮上。
        binding.quit.setOnClickListener(view -> {
            if (onQuitListener != null) {
                onQuitListener.onQuit(data);
            }
        });
    }
}
