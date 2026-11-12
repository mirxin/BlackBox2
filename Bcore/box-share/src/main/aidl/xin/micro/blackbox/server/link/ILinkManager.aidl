// ILinkManager.aidl
package xin.micro.blackbox.server.link;

import java.lang.String;

// 宿主 :black 进程里 native link 注册表的对外视图。
//
// 存在的理由：注册表本身在 native（link_service.cpp），但 app 主进程是独立的 APK
// 进程，没有任何 native 句柄。这里把它包成一个 Binder 服务，让 app 通过
// BindProvider 拿到句柄远程查询 / 下发。
//
// 每个 String 的格式见 BLinkManagerService.FIELD_*：
//   "pid,vpid,parentVpid,vuid,userId,packageName,processName"
interface ILinkManager {
    /** 已注册的子进程快照。link 不可用时返回空数组。 */
    String[] getClients();

    int getClientCount();

    /** 要求指定 pid 自杀。返回成功送达的进程数。 */
    int quit(int pid);

    /** 广播自杀请求给所有已注册子进程。返回成功送达的进程数。 */
    int quitAll();

    /** 下发需要隐藏的 so 列表；返回成功推送的进程数。 */
    int setHiddenLibraries(in String[] libraries);

    /**
     * 反向调用子进程里的 native 函数。
     *
     * @return 回包的字节；失败或没有回包时为 null
     */
    byte[] invokeClient(int pid, int functionId, in byte[] payload);
}
