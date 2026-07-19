package xin.micro.blackboxa.view.base;

import android.view.LayoutInflater;
import android.view.ViewGroup;

import androidx.recyclerview.widget.RecyclerView;
import androidx.viewbinding.ViewBinding;

import java.util.ArrayList;
import java.util.List;

public abstract class BaseAdapter<T extends ViewBinding, D> extends RecyclerView.Adapter<BaseAdapter.ViewHolder<T>> {
    private final List<D> dataList = new ArrayList<>();
    private OnItemClickListener<T, D> onItemClick;
    private OnItemLongClickListener<T, D> onLongClick;

    @Override
    public ViewHolder<T> onCreateViewHolder(ViewGroup parent, int viewType) {
        return new ViewHolder<>(getViewBinding(parent));
    }

    @Override
    public int getItemCount() {
        return dataList.size();
    }

    @Override
    public void onBindViewHolder(ViewHolder<T> holder, int position) {
        D bean = dataList.get(position);
        T binding = holder.bindIng;
        initView(binding, position, bean);

        binding.getRoot().setOnClickListener(v -> {
            if (onItemClick != null) {
                onItemClick.onItemClick(position, holder.bindIng, bean);
            }
        });

        binding.getRoot().setOnLongClickListener(v -> {
            if (onLongClick != null) {
                onLongClick.onItemLongClick(position, holder.bindIng, bean);
            }
            return true;
        });
    }

    public void replaceData(List<D> newDataList) {
        dataList.clear();
        dataList.addAll(newDataList);
        notifyDataSetChanged();
    }

    public void addData(List<D> list) {
        int index = dataList.size();
        dataList.addAll(list);
        notifyItemRangeInserted(index, list.size());
    }

    public void addData(D bean) {
        int index = dataList.size();
        dataList.add(bean);
        notifyItemRangeInserted(index, 1);
    }

    public void updateData(D bean, int position) {
        if (dataList.size() > position) {
            dataList.set(position, bean);
            notifyItemChanged(position);
        }
    }

    public int removeData(D bean) {
        int position = dataList.indexOf(bean);
        if (position >= 0) {
            removeDataAt(position);
        }
        return position;
    }

    public void removeDataAt(int position) {
        if (position >= 0) {
            dataList.remove(position);
            notifyItemRemoved(position);
            notifyItemRangeChanged(position, dataList.size() - position);
        }
    }

    public void setOnItemClick(OnItemClickListener<T, D> function) {
        this.onItemClick = function;
    }

    public void setOnItemLongClick(OnItemLongClickListener<T, D> function) {
        this.onLongClick = function;
    }

    protected LayoutInflater getLayoutInflater(ViewGroup parent) {
        return LayoutInflater.from(parent.getContext());
    }

    public abstract T getViewBinding(ViewGroup parent);

    public abstract void initView(T binding, int position, D data);

    public interface OnItemClickListener<T extends ViewBinding, D> {
        void onItemClick(int position, T binding, D data);
    }

    public interface OnItemLongClickListener<T extends ViewBinding, D> {
        void onItemLongClick(int position, T binding, D data);
    }

    public static class ViewHolder<T extends ViewBinding> extends RecyclerView.ViewHolder {
        private final T bindIng;

        public ViewHolder(T bindIng) {
            super(bindIng.getRoot());
            this.bindIng = bindIng;
        }

        public T getBindIng() {
            return bindIng;
        }
    }
}
