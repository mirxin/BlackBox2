package xin.micro.blackboxa.util;

import android.view.LayoutInflater;
import android.view.ViewGroup;

import androidx.viewbinding.ViewBinding;

public final class ViewBindingEx {
    private ViewBindingEx() {
    }

    public static <T extends ViewBinding> T newBindingViewHolder(ViewGroup viewGroup, boolean attachToParent) {
        throw new UnsupportedOperationException("Use generated binding classes directly for this project");
    }
}
