// IBUserManagerService.aidl
package xin.micro.blackbox.server.user;

// Declare any non-default types here with import statements
import xin.micro.blackbox.server.user.BUserInfo;
import java.util.List;


interface IBUserManagerService {
    BUserInfo getUserInfo(int userId);
    boolean exists(int userId);
    BUserInfo createUser(int userId);
    List<BUserInfo> getUsers();
    void deleteUser(int userId);
}
