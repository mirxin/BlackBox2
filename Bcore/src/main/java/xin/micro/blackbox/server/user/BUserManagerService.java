package xin.micro.blackbox.server.user;

import android.os.RemoteException;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ParcelFileUtils;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.utils.FileUtils;

/**
 * Created by Milk on 4/22/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>用户表只有一份状态 {@link #users}，因此只保留一把锁 {@link #userLock}。原实现里
 * {@code getUserInfo/createUser} 走 {@code userLock}，而 {@code exists/getUsers/getAllUsers}
 * 走 {@code synchronized (users)}，{@code createUserLocked} 甚至在不持任何锁的情况下
 * {@code users.put}——这些方法都是跨 Binder 线程调用的，两把锁无法互相排斥。</p>
 */
public class BUserManagerService extends IBUserManagerService.Stub implements ISystemService {
    private static final BUserManagerService service = new BUserManagerService();

    private final Map<Integer, BUserInfo> users = new HashMap<>();
    private final Object userLock = new Object();

    public static BUserManagerService get() {
        return service;
    }

    @Override
    public void systemReady() {
        scanUserL();
    }

    @Override
    public BUserInfo getUserInfo(int userId) {
        synchronized (userLock) {
            return users.get(userId);
        }
    }

    @Override
    public boolean exists(int userId) {
        synchronized (userLock) {
            return users.containsKey(userId);
        }
    }

    @Override
    public BUserInfo createUser(int userId) throws RemoteException {
        synchronized (userLock) {
            BUserInfo existing = users.get(userId);
            if (existing != null) {
                return existing;
            }
            return createUserLocked(userId);
        }
    }

    @Override
    public List<BUserInfo> getUsers() {
        synchronized (userLock) {
            List<BUserInfo> bUsers = new ArrayList<>();
            for (BUserInfo value : users.values()) {
                if (value.id >= 0) {
                    bUsers.add(value);
                }
            }
            return bUsers;
        }
    }

    public List<BUserInfo> getAllUsers() {
        synchronized (userLock) {
            return new ArrayList<>(users.values());
        }
    }

    @Override
    public void deleteUser(int userId) throws RemoteException {
        synchronized (userLock) {
            BPackageManagerService.get().deleteUser(userId);
            users.remove(userId);
            saveUserInfoLocked();
        }
        // 目录删除是纯文件操作，不必占着用户表锁。
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.User.getDir(userId));
    }

    private BUserInfo createUserLocked(int userId) {
        BUserInfo bUserInfo = new BUserInfo();
        bUserInfo.id = userId;
        bUserInfo.status = BUserStatus.ENABLE;
        users.put(userId, bUserInfo);
        saveUserInfoLocked();
        return bUserInfo;
    }

    private void saveUserInfoLocked() {
        final List<BUserInfo> bUsers = new ArrayList<>(users.values());
        ParcelFileUtils.writeAtomically(BEnvironmentX.PrivateRoot.System.Config.getUserInfoConf(),
                parcel -> parcel.writeTypedList(bUsers));
    }

    private void scanUserL() {
        synchronized (userLock) {
            ParcelFileUtils.read(BEnvironmentX.PrivateRoot.System.Config.getUserInfoConf(), parcel -> {
                ArrayList<BUserInfo> loadUsers = parcel.createTypedArrayList(BUserInfo.CREATOR);
                if (loadUsers == null) {
                    return;
                }
                users.clear();
                for (BUserInfo loadUser : loadUsers) {
                    users.put(loadUser.id, loadUser);
                }
            });
        }
    }
}
