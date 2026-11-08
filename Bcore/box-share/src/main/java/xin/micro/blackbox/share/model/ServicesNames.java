package xin.micro.blackbox.share;

public class ServicesNames {
    public static final String ACTIVITY_MANAGER = "activity_manager";
    public static final String JOB_MANAGER = "job_manager";
    public static final String PACKAGE_MANAGER = "package_manager";
    public static final String STORAGE_MANAGER = "storage_manager";
    public static final String USER_MANAGER = "user_manager";
    public static final String V_SERVICE = "v_service";
    public static final String NOTIFICATION_MANAGER = "notification_manager";
    public static final String ACCOUNT_MANAGER = "account_manager";
    public static final String LOCATION_MANAGER = "location_manager";
    /**
     * native link 注册表的只读/控制入口（见 {@code ILinkManager.aidl}）。
     *
     * <p>注册表本身在 :black 的 native 里，app 主进程只能通过这个 Binder 服务访问。
     */
    public static final String LINK_MANAGER = "link_manager";
}
