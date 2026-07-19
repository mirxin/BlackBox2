package xin.micro.blackboxa.view.list;

import androidx.annotation.NonNull;
import androidx.lifecycle.ViewModel;
import androidx.lifecycle.ViewModelProvider;

import xin.micro.blackboxa.data.AppsRepository;

public class ListFactory extends ViewModelProvider.NewInstanceFactory {
    private final AppsRepository appsRepository;

    public ListFactory(AppsRepository appsRepository) {
        this.appsRepository = appsRepository;
    }

    @NonNull
    @Override
    public <T extends ViewModel> T create(@NonNull Class<T> modelClass) {
        return (T) new ListViewModel(appsRepository);
    }
}
