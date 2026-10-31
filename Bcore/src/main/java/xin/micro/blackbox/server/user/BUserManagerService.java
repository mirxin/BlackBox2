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
 * <p>用户表只有一份状态 {@link #mUsers}，因此只保留一把锁 {@link #mUserLock}。原实现里
 * {@code getUserInfo/createUser} 走 {@code mUserLock}，而 {@code exists/getUsers/getAllUsers}
 * 走 {@code synchronized (mUsers)}，{@code createUserLocked} 甚至在不持任何锁的情况下
 * {@code mUsers.put}——这些方法都是跨 Binder 线程调用的，两把锁无法互相排斥。</p>
 */
public class BUserManagerService extends IBUserManagerService.Stub implements ISystemService {
    private static final BUserManagerService sService = new BUserManagerService();

    private final Map<Integer, BUserInfo> mUsers = new HashMap<>();
    private final Object mUserLock = new Object();

    public static BUserManagerService get() {
        return sService;
    }

    @Override
    public void systemReady() {
        scanUserL();
    }

    @Override
    public BUserInfo getUserInfo(int userId) {
        synchronized (mUserLock) {
            return mUsers.get(userId);
        }
    }

    @Override
    public boolean exists(int userId) {
        synchronized (mUserLock) {
            return mUsers.containsKey(userId);
        }
    }

    @Override
    public BUserInfo createUser(int userId) throws RemoteException {
        synchronized (mUserLock) {
            BUserInfo existing = mUsers.get(userId);
            if (existing != null) {
                return existing;
            }
            return createUserLocked(userId);
        }
    }

    @Override
    public List<BUserInfo> getUsers() {
        synchronized (mUserLock) {
            List<BUserInfo> bUsers = new ArrayList<>();
            for (BUserInfo value : mUsers.values()) {
                if (value.id >= 0) {
                    bUsers.add(value);
                }
            }
            return bUsers;
        }
    }

    public List<BUserInfo> getAllUsers() {
        synchronized (mUserLock) {
            return new ArrayList<>(mUsers.values());
        }
    }

    @Override
    public void deleteUser(int userId) throws RemoteException {
        synchronized (mUserLock) {
            BPackageManagerService.get().deleteUser(userId);
            mUsers.remove(userId);
            saveUserInfoLocked();
        }
        // 目录删除是纯文件操作，不必占着用户表锁。
        FileUtils.deleteDir(BEnvironmentX.PrivateRoot.Data.User.getDir(userId));
    }

    private BUserInfo createUserLocked(int userId) {
        BUserInfo bUserInfo = new BUserInfo();
        bUserInfo.id = userId;
        bUserInfo.status = BUserStatus.ENABLE;
        mUsers.put(userId, bUserInfo);
        saveUserInfoLocked();
        return bUserInfo;
    }

    private void saveUserInfoLocked() {
        final List<BUserInfo> bUsers = new ArrayList<>(mUsers.values());
        ParcelFileUtils.writeAtomically(BEnvironmentX.PrivateRoot.System.Config.getUserInfoConf(),
                parcel -> parcel.writeTypedList(bUsers));
    }

    private void scanUserL() {
        synchronized (mUserLock) {
            ParcelFileUtils.read(BEnvironmentX.PrivateRoot.System.Config.getUserInfoConf(), parcel -> {
                ArrayList<BUserInfo> loadUsers = parcel.createTypedArrayList(BUserInfo.CREATOR);
                if (loadUsers == null) {
                    return;
                }
                mUsers.clear();
                for (BUserInfo loadUser : loadUsers) {
                    mUsers.put(loadUser.id, loadUser);
                }
            });
        }
    }
}
