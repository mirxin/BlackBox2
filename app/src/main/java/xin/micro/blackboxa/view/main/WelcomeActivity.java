package xin.micro.blackboxa.view.main;

import android.content.Intent;
import android.os.Bundle;

import androidx.appcompat.app.AppCompatActivity;
import androidx.lifecycle.ViewModelProvider;

import xin.micro.blackboxa.util.InjectionUtil;
import xin.micro.blackboxa.view.list.ListViewModel;

public class WelcomeActivity extends AppCompatActivity {
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        jump();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        previewInstalledAppList();
        jump();
    }

    private void jump() {
        Intent intent = new Intent(this, MainActivity.class);
        startActivity(intent);
        finish();
    }

    private void previewInstalledAppList() {
        ListViewModel viewModel = new ViewModelProvider(this, InjectionUtil.getListFactory())
                .get(ListViewModel.class);
        viewModel.previewInstalledList();
    }
}
