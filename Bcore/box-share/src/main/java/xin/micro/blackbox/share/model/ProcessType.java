package xin.micro.blackbox.share.model;

/**
 * Process type
 */
public enum ProcessType {
    /**
     * Server process / 服务线程(例如通知)
     */
    Server,
    /**
     * Virtual app process / 虚拟应用线程(子线程)
     */
    BAppClient,
    /**
     * Main process / 主线程
     */
    Main,
}